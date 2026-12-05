#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <switch.h>

#include "android_shim.h"
#include "config.h"
#include "error.h"
#include "imports.h"
#include "jni_fake.h"
#include "libc_shim.h"
#include "perf_trace.h"
#include "ue4_hooks.h"
#include "corner_tactics.h"
#include "util.h"

#define AINPUT_EVENT_TYPE_KEY 1
#define AINPUT_EVENT_TYPE_MOTION 2
#define AMOTION_EVENT_ACTION_DOWN 0
#define AMOTION_EVENT_ACTION_UP 1
#define AMOTION_EVENT_ACTION_MOVE 2
#define AMOTION_EVENT_ACTION_POINTER_DOWN 5
#define AMOTION_EVENT_ACTION_POINTER_UP 6
#define AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT 8
#define AINPUT_SOURCE_TOUCHSCREEN 0x00001002
#define ALOOPER_EVENT_INPUT 1
#define ALOOPER_POLL_WAKE -1
#define ALOOPER_POLL_CALLBACK -2
#define ALOOPER_POLL_TIMEOUT -3
#define ALOOPER_POLL_ERROR -4

typedef struct ANativeActivity ANativeActivity;

typedef struct {
  void (*onStart)(ANativeActivity *activity);
  void (*onResume)(ANativeActivity *activity);
  void *(*onSaveInstanceState)(ANativeActivity *activity, size_t *out_size);
  void (*onPause)(ANativeActivity *activity);
  void (*onStop)(ANativeActivity *activity);
  void (*onDestroy)(ANativeActivity *activity);
  void (*onWindowFocusChanged)(ANativeActivity *activity, int focused);
  void (*onNativeWindowCreated)(ANativeActivity *activity, void *window);
  void (*onNativeWindowResized)(ANativeActivity *activity, void *window);
  void (*onNativeWindowRedrawNeeded)(ANativeActivity *activity, void *window);
  void (*onNativeWindowDestroyed)(ANativeActivity *activity, void *window);
  void (*onInputQueueCreated)(ANativeActivity *activity, void *queue);
  void (*onInputQueueDestroyed)(ANativeActivity *activity, void *queue);
  void (*onContentRectChanged)(ANativeActivity *activity, const void *rect);
  void (*onConfigurationChanged)(ANativeActivity *activity);
  void (*onLowMemory)(ANativeActivity *activity);
} ANativeActivityCallbacks;

struct ANativeActivity {
  ANativeActivityCallbacks *callbacks;
  void *vm;
  void *env;
  void *clazz;
  const char *internalDataPath;
  const char *externalDataPath;
  int32_t sdkVersion;
  void *instance;
  void *assetManager;
  const char *obbPath;
};

typedef struct {
  int fd;
  int ident;
  int events;
  int (*callback)(int, int, void *);
  void *data;
} FakeLooperFd;

typedef struct {
  FakeLooperFd fds[8];
  int count;
} FakeLooper;

typedef struct {
  int pointer_id;
  float x;
  float y;
} FakeMotionPointer;

#define MAX_FAKE_MOTION_POINTERS 8

typedef struct {
  int type;
  int device_id;
  int source;
  int action;
  int flags;
  int keycode;
  int meta_state;
  int button_state;
  uint32_t pointer_count;
  FakeMotionPointer pointers[MAX_FAKE_MOTION_POINTERS];
} FakeInputEvent;

typedef struct {
  pthread_mutex_t mutex;
  FakeInputEvent *events[64];
  unsigned int head;
  unsigned int tail;
  int pipe_fd[2];
  FakeLooper *looper;
} FakeInputQueue;

static _Thread_local FakeLooper tls_looper;
static FakeInputQueue input_queue;
static ANativeActivity activity;
static ANativeActivityCallbacks activity_callbacks;
static float previous_left_axis_x;
static float previous_left_axis_y;
static int previous_left_axis_valid;

// The Switch reports the active Npad style independently from the button
// samples.  Keep the profile separate from the gameplay bridge so a single
// Joy-Con's physical face/d-pad controls can be translated consistently in
// menus, match play, set pieces and pause/game-plan screens.
typedef enum {
  CONTROLLER_PROFILE_FULL = 0,
  CONTROLLER_PROFILE_SINGLE_LEFT = 1,
  CONTROLLER_PROFILE_SINGLE_RIGHT = 2,
} ControllerProfile;

static int previous_profile_p1 = CONTROLLER_PROFILE_FULL;
static int previous_profile_p2 = CONTROLLER_PROFILE_FULL;
static int controller_profiles_initialized;
static _Alignas(4) uint32_t controller_profile_published[2];

typedef struct {
  FakeMotionPointer pointers[MAX_FAKE_MOTION_POINTERS];
  uint32_t count;
} FakeTouchState;

typedef enum {
  VIRTUAL_SURFACE_NONE = 0,
  VIRTUAL_SURFACE_BUTTON,
  VIRTUAL_SURFACE_CROSS,
} VirtualSurfaceOwner;

typedef struct {
  VirtualSurfaceOwner owner;
  uint64_t started_ms;
  int moved;
} VirtualSurfaceState;

static FakeTouchState active_touch_state;
static VirtualSurfaceState pass_surface;
static VirtualSurfaceState through_surface;
static VirtualSurfaceState shoot_surface;
static VirtualSurfaceState pause_surface;
static int replay_touch_requested;
static uint64_t previous_hid_buttons;
static uint64_t previous_hid_buttons_p2;
static uint64_t previous_menu_buttons;
static uint64_t previous_menu_buttons_p2;
static uint32_t previous_team_selector_buttons[2];
static uint32_t native_setplay_owner_pad;
static int previous_mobile_context_mode;
static float physical_touch_start_x;
static float physical_touch_start_y;
static float physical_touch_last_x;
static float physical_touch_last_y;
static int physical_touch_tracking;
static uint32_t synthetic_input_generation = 1;
static int previous_synthetic_input_context = -1;
static uint64_t compact_menu_tap_until_ms;
static float compact_menu_tap_x;
static float compact_menu_tap_y;

enum {
  SYNTHETIC_INPUT_NONE = 0,
  SYNTHETIC_INPUT_REPLAY = 1,
  SYNTHETIC_INPUT_GAMEPLAY = 2,
  SYNTHETIC_INPUT_MENU = 3,
  SYNTHETIC_INPUT_GOAL_DEMO = 4,
  SYNTHETIC_INPUT_SET_PIECE_SELECTOR = 5,
  SYNTHETIC_INPUT_TUTORIAL = 6,
  SYNTHETIC_INPUT_SETPLAY_BASE = 8,
  SYNTHETIC_INPUT_CURSOR_BASE = 16,
  SYNTHETIC_INPUT_PENALTY_BASE = 32,
};

enum {
  FAKE_POINTER_PHYSICAL = 0,
  // cobra::game::TouchPanel only accepts pointer IDs 0..9. Reserve 0 for the
  // real Switch touchscreen and keep every controller finger inside that ABI.
  FAKE_POINTER_STICK = 1,
  FAKE_POINTER_PASS = 2,
  FAKE_POINTER_THROUGH = 3,
  FAKE_POINTER_SHOOT = 4,
  FAKE_POINTER_DASH = 5,
  FAKE_POINTER_PAUSE = 6,
  FAKE_POINTER_MENU = 7,
  FAKE_POINTER_MENU_SCROLL = 8,
  FAKE_POINTER_MENU_BACK = 9,
  FAKE_POINTER_CAMERA = FAKE_POINTER_PAUSE,
  FAKE_POINTER_GAMEPLAN_CURSOR = FAKE_POINTER_MENU,
  FAKE_POINTER_GAMEPLAN_PLAY = FAKE_POINTER_MENU_SCROLL,
  FAKE_POINTER_CONTEXT_ACTION = FAKE_POINTER_MENU,
  // Replay and menu/gameplan surfaces never coexist; reuse the final slot.
  FAKE_POINTER_REPLAY = FAKE_POINTER_MENU_BACK,
  FAKE_POINTER_CINEMATIC = FAKE_POINTER_MENU_BACK,
  // Penalty is the only gameplay surface that may need two concurrent local
  // gestures. Menu/replay pointers never coexist with it, so keep one stable
  // pointer identity per controller.
  FAKE_POINTER_PENALTY_P1 = FAKE_POINTER_MENU_BACK,
  FAKE_POINTER_PENALTY_P2 = FAKE_POINTER_MENU_SCROLL,
};

#define FAKE_PIPE_BASE 0x70000000
#define FAKE_PIPE_COUNT 32
#define FAKE_PIPE_CAPACITY 4096

typedef struct {
  int used;
  int read_open;
  int write_open;
  int flags;
  pthread_mutex_t mutex;
  unsigned char bytes[FAKE_PIPE_CAPACITY];
  size_t head;
  size_t count;
} FakePipe;

static FakePipe fake_pipes[FAKE_PIPE_COUNT];
static pthread_mutex_t fake_pipe_table_mutex = PTHREAD_MUTEX_INITIALIZER;
static int close_epoll_fd(int fd);

static FakePipe *fake_pipe_for_fd(int fd, int *write_end) {
  const int index = (fd - FAKE_PIPE_BASE) / 2;
  if (fd < FAKE_PIPE_BASE || index < 0 || index >= FAKE_PIPE_COUNT)
    return NULL;
  FakePipe *pipe = &fake_pipes[index];
  if (!pipe->used)
    return NULL;
  if (write_end)
    *write_end = (fd - FAKE_PIPE_BASE) & 1;
  return pipe;
}

int pipe_fake(int pipefd[2]) {
  if (!pipefd) {
    errno = EFAULT;
    return -1;
  }
  pthread_mutex_lock(&fake_pipe_table_mutex);
  for (int i = 0; i < FAKE_PIPE_COUNT; i++) {
    FakePipe *pipe = &fake_pipes[i];
    if (pipe->used)
      continue;
    memset(pipe, 0, sizeof(*pipe));
    pthread_mutex_init(&pipe->mutex, NULL);
    pipe->used = 1;
    pipe->read_open = 1;
    pipe->write_open = 1;
    pipefd[0] = FAKE_PIPE_BASE + i * 2;
    pipefd[1] = pipefd[0] + 1;
    pthread_mutex_unlock(&fake_pipe_table_mutex);
    return 0;
  }
  pthread_mutex_unlock(&fake_pipe_table_mutex);
  errno = EMFILE;
  return -1;
}

ssize_t read_dispatch_fake(int fd, void *buf, size_t count) {
  if (fd == FAKE_URANDOM_FD) {
    if (!buf && count) {
      errno = EFAULT;
      return -1;
    }
    randomGet(buf, count);
    return (ssize_t)count;
  }
  int write_end = 0;
  FakePipe *pipe = fake_pipe_for_fd(fd, &write_end);
  if (!pipe)
    return read(fd, buf, count);
  if (write_end || !pipe->read_open) {
    errno = EBADF;
    return -1;
  }

  pthread_mutex_lock(&pipe->mutex);
  if (!pipe->count) {
    const int writer_closed = !pipe->write_open;
    pthread_mutex_unlock(&pipe->mutex);
    if (writer_closed)
      return 0;
    errno = EAGAIN;
    return -1;
  }
  if (count > pipe->count)
    count = pipe->count;
  for (size_t i = 0; i < count; i++)
    ((unsigned char *)buf)[i] =
        pipe->bytes[(pipe->head + i) % FAKE_PIPE_CAPACITY];
  pipe->head = (pipe->head + count) % FAKE_PIPE_CAPACITY;
  pipe->count -= count;
  pthread_mutex_unlock(&pipe->mutex);
  return (ssize_t)count;
}

ssize_t write_dispatch_fake(int fd, const void *buf, size_t count) {
  int write_end = 0;
  FakePipe *pipe = fake_pipe_for_fd(fd, &write_end);
  if (!pipe)
    return write(fd, buf, count);
  if (!write_end || !pipe->write_open || !pipe->read_open) {
    errno = EPIPE;
    return -1;
  }

  pthread_mutex_lock(&pipe->mutex);
  const size_t available = FAKE_PIPE_CAPACITY - pipe->count;
  if (count > available)
    count = available;
  for (size_t i = 0; i < count; i++)
    pipe->bytes[(pipe->head + pipe->count + i) % FAKE_PIPE_CAPACITY] =
        ((const unsigned char *)buf)[i];
  pipe->count += count;
  pthread_mutex_unlock(&pipe->mutex);
  if (!count) {
    errno = EAGAIN;
    return -1;
  }
  return (ssize_t)count;
}

int close_dispatch_fake(int fd) {
  if (fd == FAKE_URANDOM_FD)
    return 0;
  int write_end = 0;
  FakePipe *pipe = fake_pipe_for_fd(fd, &write_end);
  if (!pipe)
    return close_epoll_fd(fd) ? 0 : close(fd);

  pthread_mutex_lock(&pipe->mutex);
  if (write_end)
    pipe->write_open = 0;
  else
    pipe->read_open = 0;
  const int release = !pipe->read_open && !pipe->write_open;
  pthread_mutex_unlock(&pipe->mutex);
  if (release) {
    pthread_mutex_lock(&fake_pipe_table_mutex);
    pthread_mutex_destroy(&pipe->mutex);
    memset(pipe, 0, sizeof(*pipe));
    pthread_mutex_unlock(&fake_pipe_table_mutex);
  }
  return 0;
}

int fcntl_dispatch_fake(int fd, int cmd, ...) {
  int write_end = 0;
  FakePipe *pipe = fake_pipe_for_fd(fd, &write_end);
  if (pipe) {
    if (cmd == F_GETFL)
      return pipe->flags;
    if (cmd == F_GETFD)
      return 0;
    va_list args;
    va_start(args, cmd);
    const int value = va_arg(args, int);
    va_end(args);
    if (cmd == F_SETFL) {
      pipe->flags = value;
      return 0;
    }
    if (cmd == F_SETFD)
      return 0;
    errno = EINVAL;
    return -1;
  }

  if (cmd == F_GETFL || cmd == F_GETFD)
    return fcntl_fake(fd, cmd);
  va_list args;
  va_start(args, cmd);
  const int value = va_arg(args, int);
  va_end(args);
  return fcntl_fake(fd, cmd, value);
}

static int poll_fake_pipes(struct pollfd *fds, nfds_t nfds) {
  int ready = 0;
  for (nfds_t i = 0; i < nfds; i++) {
    int write_end = 0;
    FakePipe *pipe = fake_pipe_for_fd(fds[i].fd, &write_end);
    if (!pipe)
      continue;
    fds[i].revents = 0;
    pthread_mutex_lock(&pipe->mutex);
    if (!write_end && (fds[i].events & POLLIN) && pipe->count)
      fds[i].revents |= POLLIN;
    if (write_end && (fds[i].events & POLLOUT) &&
        pipe->count < FAKE_PIPE_CAPACITY && pipe->read_open)
      fds[i].revents |= POLLOUT;
    if ((!write_end && !pipe->write_open) || (write_end && !pipe->read_open))
      fds[i].revents |= POLLHUP;
    pthread_mutex_unlock(&pipe->mutex);
    if (fds[i].revents)
      ready++;
  }
  return ready;
}

int poll_dispatch_fake(void *fds_ptr, unsigned long nfds_value, int timeout_ms) {
  struct pollfd *fds = fds_ptr;
  const nfds_t nfds = (nfds_t)nfds_value;
  struct pollfd native_stack[64];
  struct pollfd *native = native_stack;
  if (nfds > sizeof(native_stack) / sizeof(native_stack[0])) {
    if (nfds > SIZE_MAX / sizeof(*native)) {
      errno = ENOMEM;
      return -1;
    }
    native = malloc(nfds * sizeof(*native));
    if (!native) {
      errno = ENOMEM;
      return -1;
    }
  }

  int elapsed = 0;
  for (;;) {
    nfds_t native_count = 0;
    for (nfds_t i = 0; i < nfds; i++) {
      fds[i].revents = 0;
      if (fds[i].fd < 0 || fake_pipe_for_fd(fds[i].fd, NULL))
        continue;
      native[native_count] = fds[i];
      native[native_count].revents = 0;
      native_count++;
    }
    int ready = native_count ? poll(native, native_count, 0) : 0;
    if (ready < 0) {
      if (native != native_stack)
        free(native);
      return -1;
    }
    nfds_t native_index = 0;
    for (nfds_t i = 0; i < nfds; i++) {
      if (fds[i].fd < 0 || fake_pipe_for_fd(fds[i].fd, NULL))
        continue;
      fds[i].revents = native[native_index++].revents;
    }
    ready += poll_fake_pipes(fds, nfds);
    if (ready || timeout_ms == 0 || (timeout_ms > 0 && elapsed >= timeout_ms)) {
      if (native != native_stack)
        free(native);
      return ready;
    }
    svcSleepThread(1000000LL);
    elapsed++;
  }
}

ssize_t readv_fake(int fd, const void *iov_ptr, int iov_count) {
  const struct iovec *iov = iov_ptr;
  ssize_t total = 0;
  for (int i = 0; i < iov_count; i++) {
    const ssize_t result =
        read_dispatch_fake(fd, iov[i].iov_base, iov[i].iov_len);
    if (result < 0)
      return total ? total : result;
    total += result;
    if ((size_t)result < iov[i].iov_len)
      break;
  }
  return total;
}

ssize_t writev_fake(int fd, const void *iov_ptr, int iov_count) {
  const struct iovec *iov = iov_ptr;
  ssize_t total = 0;
  for (int i = 0; i < iov_count; i++) {
    const ssize_t result =
        write_dispatch_fake(fd, iov[i].iov_base, iov[i].iov_len);
    if (result < 0)
      return total ? total : result;
    total += result;
    if ((size_t)result < iov[i].iov_len)
      break;
  }
  return total;
}

static void input_queue_init(void) {
  memset(&input_queue, 0, sizeof(input_queue));
  pthread_mutex_init(&input_queue.mutex, NULL);
  if (pipe_fake(input_queue.pipe_fd) < 0)
    fatal_error("Could not create Android input pipe.");
  fcntl_dispatch_fake(input_queue.pipe_fd[0], F_SETFL, O_NONBLOCK);
  fcntl_dispatch_fake(input_queue.pipe_fd[1], F_SETFL, O_NONBLOCK);
}

static int input_queue_push(FakeInputEvent *event) {
  int queued = 0;
  pthread_mutex_lock(&input_queue.mutex);

  // Android may batch touch MOVE samples before the application consumes
  // them.  Our producer runs independently from UE4, so retaining every
  // intermediate analog-stick position can otherwise fill the 64-event ring
  // while a gameplay frame is busy.  Replace the newest unconsumed MOVE when
  // its pointer topology is unchanged; DOWN/UP transitions are never merged.
  if ((event->action & 0xff) == AMOTION_EVENT_ACTION_MOVE &&
      input_queue.head != input_queue.tail) {
    const unsigned int previous_index =
        (input_queue.tail + 63) % 64;
    FakeInputEvent *previous = input_queue.events[previous_index];
    int same_topology =
        previous &&
        (previous->action & 0xff) == AMOTION_EVENT_ACTION_MOVE &&
        previous->pointer_count == event->pointer_count;
    for (uint32_t index = 0;
         same_topology && index < event->pointer_count; index++) {
      if (previous->pointers[index].pointer_id !=
          event->pointers[index].pointer_id)
        same_topology = 0;
    }
    if (same_topology) {
      *previous = *event;
      queued = 1;
      pthread_mutex_unlock(&input_queue.mutex);
      free(event);
      return queued;
    }
  }

  const unsigned int next = (input_queue.tail + 1) % 64;
  if (next != input_queue.head) {
    input_queue.events[input_queue.tail] = event;
    input_queue.tail = next;
    const uint8_t wake = 1;
    (void)write_dispatch_fake(input_queue.pipe_fd[1], &wake, sizeof(wake));
    event = NULL;
    queued = 1;
  }
  pthread_mutex_unlock(&input_queue.mutex);
  free(event);
  return queued;
}

static int push_motion_snapshot(int action, const FakeTouchState *state) {
  FakeInputEvent *event = calloc(1, sizeof(*event));
  if (!event)
    return 0;
  event->type = AINPUT_EVENT_TYPE_MOTION;
  event->device_id = 0;
  event->source = AINPUT_SOURCE_TOUCHSCREEN;
  event->action = action;
  event->pointer_count = state->count;
  memcpy(event->pointers, state->pointers,
         state->count * sizeof(state->pointers[0]));
  const int queued = input_queue_push(event);

#ifdef DEBUG_LOG
  static unsigned int transition_log_count;
  static unsigned int move_log_count;
  const int is_move = (action & 0xff) == AMOTION_EVENT_ACTION_MOVE;
  const int should_log =
      queued && ((is_move && move_log_count < 24) ||
                 (!is_move && transition_log_count < 256));
  if (should_log) {
    if (is_move)
      move_log_count++;
    else
      transition_log_count++;
    char line[384];
    int used = snprintf(line, sizeof(line),
                        "input: motion action=0x%x count=%u", action,
                        state->count);
    for (uint32_t index = 0;
         index < state->count && used > 0 && used < (int)sizeof(line);
         index++) {
      const int written = snprintf(
          line + used, sizeof(line) - (size_t)used, " id%d=%.0f,%.0f",
          state->pointers[index].pointer_id, state->pointers[index].x,
          state->pointers[index].y);
      if (written < 0)
        break;
      used += written;
    }
    debugPrintf("%s\n", line);
  }
#endif
  return queued;
}

static int touch_state_find(const FakeTouchState *state, int pointer_id) {
  for (uint32_t index = 0; index < state->count; index++) {
    if (state->pointers[index].pointer_id == pointer_id)
      return (int)index;
  }
  return -1;
}

static int touch_state_append(FakeTouchState *state, int pointer_id, float x,
                              float y) {
  if (state->count >= MAX_FAKE_MOTION_POINTERS ||
      touch_state_find(state, pointer_id) >= 0)
    return 0;
  state->pointers[state->count++] =
      (FakeMotionPointer){pointer_id, x, y};
  return 1;
}

// Reconcile one immutable Android MotionEvent snapshot at a time. Pointer
// additions/removals are committed only after their event enters the queue, so
// a temporarily full queue cannot leave UE4 with a permanently stuck finger.
static void reconcile_touch_state(const FakeTouchState *desired) {
  FakeTouchState moved = active_touch_state;
  int coordinates_changed = 0;
  for (uint32_t index = 0; index < moved.count; index++) {
    const int desired_index =
        touch_state_find(desired, moved.pointers[index].pointer_id);
    if (desired_index < 0)
      continue;
    const FakeMotionPointer *target = &desired->pointers[desired_index];
    if (fabsf(moved.pointers[index].x - target->x) >= 0.75f ||
        fabsf(moved.pointers[index].y - target->y) >= 0.75f) {
      moved.pointers[index].x = target->x;
      moved.pointers[index].y = target->y;
      coordinates_changed = 1;
    }
  }
  if (coordinates_changed) {
    if (!push_motion_snapshot(AMOTION_EVENT_ACTION_MOVE, &moved))
      return;
    active_touch_state = moved;
  }

  for (int index = (int)active_touch_state.count - 1; index >= 0; index--) {
    const int pointer_id = active_touch_state.pointers[index].pointer_id;
    if (touch_state_find(desired, pointer_id) >= 0)
      continue;
    const int action =
        active_touch_state.count == 1
            ? AMOTION_EVENT_ACTION_UP
            : AMOTION_EVENT_ACTION_POINTER_UP |
                  (index << AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    if (!push_motion_snapshot(action, &active_touch_state))
      return;
    memmove(&active_touch_state.pointers[index],
            &active_touch_state.pointers[index + 1],
            (active_touch_state.count - (uint32_t)index - 1) *
                sizeof(active_touch_state.pointers[0]));
    active_touch_state.count--;
  }

  for (uint32_t desired_index = 0; desired_index < desired->count;
       desired_index++) {
    const FakeMotionPointer *point = &desired->pointers[desired_index];
    if (touch_state_find(&active_touch_state, point->pointer_id) >= 0)
      continue;
    FakeTouchState added = active_touch_state;
    if (!touch_state_append(&added, point->pointer_id, point->x, point->y))
      continue;
    const int action =
        added.count == 1
            ? AMOTION_EVENT_ACTION_DOWN
            : AMOTION_EVENT_ACTION_POINTER_DOWN |
                  ((int)(added.count - 1)
                   << AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    if (!push_motion_snapshot(action, &added))
      return;
    active_touch_state = added;
  }
}

static void merge_npad_state(const HidNpadCommonState *state, u64 *buttons,
                             HidAnalogStickState *left_stick,
                             int *have_left_stick,
                             HidAnalogStickState *right_stick,
                             int *have_right_stick) {
  *buttons |= state->buttons;
  const int64_t candidate_magnitude =
      (int64_t)state->analog_stick_l.x * state->analog_stick_l.x +
      (int64_t)state->analog_stick_l.y * state->analog_stick_l.y;
  const int64_t current_magnitude =
      (int64_t)left_stick->x * left_stick->x +
      (int64_t)left_stick->y * left_stick->y;
  if (!*have_left_stick || candidate_magnitude > current_magnitude) {
    *left_stick = state->analog_stick_l;
    *have_left_stick = 1;
  }
  const int64_t right_candidate_magnitude =
      (int64_t)state->analog_stick_r.x * state->analog_stick_r.x +
      (int64_t)state->analog_stick_r.y * state->analog_stick_r.y;
  const int64_t right_current_magnitude =
      (int64_t)right_stick->x * right_stick->x +
      (int64_t)right_stick->y * right_stick->y;
  if (!*have_right_stick ||
      right_candidate_magnitude > right_current_magnitude) {
    *right_stick = state->analog_stick_r;
    *have_right_stick = 1;
  }
}

static ControllerProfile controller_profile_from_style(u32 style_set) {
  // A JoyDual/FullKey/Handheld style has the normal face-button layout.  The
  // single-style bits are mutually exclusive in the active style set; check
  // them only after the full-control styles so a transient capability mask
  // never turns a paired controller into a single profile.
  if (style_set & (HidNpadStyleTag_NpadFullKey |
                   HidNpadStyleTag_NpadHandheld |
                   HidNpadStyleTag_NpadJoyDual))
    return CONTROLLER_PROFILE_FULL;
  if (style_set & HidNpadStyleTag_NpadJoyLeft)
    return CONTROLLER_PROFILE_SINGLE_LEFT;
  if (style_set & HidNpadStyleTag_NpadJoyRight)
    return CONTROLLER_PROFILE_SINGLE_RIGHT;
  return CONTROLLER_PROFILE_FULL;
}

// A single Joy-Con is held horizontally, so its physical stick axes need a
// quarter-turn before they enter the logical LS path.  The two Joy-Con sides
// face opposite directions when held horizontally:
//   left Joy-Con:  Up -> Left, Left -> Down, Down -> Right, Right -> Up
//   right Joy-Con: Down -> Left, Right -> Down, Up -> Right, Left -> Up
// Apply the side-specific rotation after selecting the one available stick so
// menu arrows, virtual touch, and the native lab all consume one LS frame.
static void controller_profile_map_stick(ControllerProfile profile,
                                         HidAnalogStickState *left_stick,
                                         int *have_left_stick,
                                         HidAnalogStickState *right_stick,
                                         int *have_right_stick) {
  if (profile == CONTROLLER_PROFILE_FULL)
    return;

  HidAnalogStickState source = {0};
  int have_source = 0;
  if (profile == CONTROLLER_PROFILE_SINGLE_RIGHT) {
    source = *right_stick;
    have_source = *have_right_stick;
  } else {
    source = *left_stick;
    have_source = *have_left_stick;
  }
  if (have_source) {
    const int32_t physical_x = source.x;
    const int32_t physical_y = source.y;
    // libnx stick Y is positive upward.  The right Joy-Con needs the inverse
    // quarter-turn from the left Joy-Con because its horizontal grip faces the
    // opposite direction.
    if (profile == CONTROLLER_PROFILE_SINGLE_RIGHT) {
      // (x, y) -> (y, -x): Down -> Left, Right -> Down, Up -> Right, Left -> Up.
      source.x = physical_y;
      source.y = -physical_x;
    } else {
      // (x, y) -> (-y, x): Up -> Left, Left -> Down, Down -> Right, Right -> Up.
      source.x = -physical_y;
      source.y = physical_x;
    }
  }
  *left_stick = source;
  *have_left_stick = have_source;
  memset(right_stick, 0, sizeof(*right_stick));
  *have_right_stick = 0;
}

static const char *controller_profile_name(ControllerProfile profile) {
  switch (profile) {
  case CONTROLLER_PROFILE_SINGLE_LEFT:
    return "single-left";
  case CONTROLLER_PROFILE_SINGLE_RIGHT:
    return "single-right";
  default:
    return "full";
  }
}

uint32_t android_controller_profile(uint32_t pad) {
  if (pad > 1)
    return PES_CONTROLLER_PROFILE_FULL;
  return __atomic_load_n(&controller_profile_published[pad],
                         __ATOMIC_ACQUIRE);
}

// Translate physical single Joy-Con controls to the logical Switch/PES face
// layout.  Keep shoulder/Start/Minus and sticks untouched.  D-pad bits on a
// left Joy-Con and face bits on a right Joy-Con are consumed by this alias
// table rather than leaking as a second action.
static u64 controller_profile_map_buttons(u64 raw, ControllerProfile profile) {
  if (profile == CONTROLLER_PROFILE_SINGLE_LEFT) {
    u64 mapped = raw & ~(HidNpadButton_Up | HidNpadButton_Down |
                         HidNpadButton_Left | HidNpadButton_Right);
    if (raw & HidNpadButton_Up)
      mapped |= HidNpadButton_Y;
    if (raw & HidNpadButton_Left)
      mapped |= HidNpadButton_B;
    if (raw & HidNpadButton_Right)
      mapped |= HidNpadButton_X;
    if (raw & HidNpadButton_Down)
      mapped |= HidNpadButton_A;
    return mapped;
  }
  if (profile == CONTROLLER_PROFILE_SINGLE_RIGHT) {
    u64 mapped = raw & ~(HidNpadButton_B | HidNpadButton_A |
                         HidNpadButton_Y | HidNpadButton_X);
    if (raw & HidNpadButton_B)
      mapped |= HidNpadButton_Y;
    if (raw & HidNpadButton_A)
      mapped |= HidNpadButton_B;
    if (raw & HidNpadButton_Y)
      mapped |= HidNpadButton_X;
    if (raw & HidNpadButton_X)
      mapped |= HidNpadButton_A;
    return mapped;
  }
  return raw;
}

// Our custom menu/pause handlers consume the same logical A/B buttons as the
// match bridge. Use the already profile-adjusted LS as an alternate arrow pad
// for every controller: full pads keep their natural axes, while horizontal
// Joy-Con L/R have already received their side-specific quarter-turn above.
// This keeps Game Plan focus navigation identical across controller profiles.
static u64 controller_profile_menu_buttons(
    u64 raw, ControllerProfile profile,
    const HidAnalogStickState *left_stick, int have_left_stick) {
  u64 mapped = controller_profile_map_buttons(raw, profile);
  if (have_left_stick) {
    const int threshold = JOYSTICK_MAX / 3;
    if (left_stick->y > threshold)
      mapped |= HidNpadButton_Up;
    if (left_stick->y < -threshold)
      mapped |= HidNpadButton_Down;
    if (left_stick->x < -threshold)
      mapped |= HidNpadButton_Left;
    if (left_stick->x > threshold)
      mapped |= HidNpadButton_Right;
  }
  return mapped;
}

// The full-screen two-player selector is not a native touch menu. Translate
// its logical controls explicitly instead of passing raw HidNpadButton bits to
// a compact 0..15 pad mask. This also makes the already-rotated LS the arrow
// source for both horizontal Joy-Con sides.
static uint32_t controller_team_selector_buttons(
    u64 buttons, const HidAnalogStickState *left_stick, int have_left_stick) {
  uint32_t mapped = 0;
  if (buttons & HidNpadButton_B) mapped |= 1u << 0;
  if (buttons & HidNpadButton_A) mapped |= 1u << 1;
  if (buttons & HidNpadButton_Up) mapped |= 1u << 10;
  if (buttons & HidNpadButton_Down) mapped |= 1u << 11;
  if (buttons & HidNpadButton_Left) mapped |= 1u << 12;
  if (buttons & HidNpadButton_Right) mapped |= 1u << 13;
  if (have_left_stick) {
    const int threshold = JOYSTICK_MAX / 3;
    if (left_stick->y > threshold) mapped |= 1u << 10;
    if (left_stick->y < -threshold) mapped |= 1u << 11;
    if (left_stick->x < -threshold) mapped |= 1u << 12;
    if (left_stick->x > threshold) mapped |= 1u << 13;
  }
  return mapped;
}

static uint32_t menu_pad_buttons(u64 buttons,
                                 const HidAnalogStickState *left_stick,
                                 int have_left_stick) {
  uint32_t mapped = 0;
  // Matchmaking screens use the synthetic touch target below for a single,
  // deterministic Back action; suppress the native B bit there to avoid a
  // double-pop/double-footer activation. Other menu windows retain native B.
  if ((buttons & HidNpadButton_B) &&
      !pes_controller_menu_back_target(NULL, NULL))
    mapped |= 1u << 0;
  if (buttons & HidNpadButton_A) mapped |= 1u << 1;
  if (buttons & HidNpadButton_Y) mapped |= 1u << 2;
  if (buttons & HidNpadButton_X) mapped |= 1u << 3;
  if (buttons & HidNpadButton_L) mapped |= 1u << 4;
  if (buttons & HidNpadButton_ZL) mapped |= 1u << 5;
  if (buttons & HidNpadButton_StickL) mapped |= 1u << 6;
  if (buttons & HidNpadButton_R) mapped |= 1u << 7;
  if (buttons & HidNpadButton_ZR) mapped |= 1u << 8;
  if (buttons & HidNpadButton_StickR) mapped |= 1u << 9;
  if (buttons & HidNpadButton_Up) mapped |= 1u << 10;
  if (buttons & HidNpadButton_Down) mapped |= 1u << 11;
  if (buttons & HidNpadButton_Left) mapped |= 1u << 12;
  if (buttons & HidNpadButton_Right) mapped |= 1u << 13;
  if (buttons & HidNpadButton_Plus) mapped |= 1u << 14;
  if (buttons & HidNpadButton_Minus) mapped |= 1u << 15;

  // The left stick is an alternate menu arrow pad. Gameplay keeps using the
  // same stick through the virtual touch controls, so this is only emitted
  // while the menu bridge is active.
  if (have_left_stick) {
    const int threshold = JOYSTICK_MAX / 3;
    // Switch HID reports positive Y when the stick is pushed upward.
    if (left_stick->y > threshold) mapped |= 1u << 10;
    if (left_stick->y < -threshold) mapped |= 1u << 11;
    if (left_stick->x < -threshold) mapped |= 1u << 12;
    if (left_stick->x > threshold) mapped |= 1u << 13;
  }
  return mapped;
}

static void emit_menu_pad_input(const HidAnalogStickState *left_stick,
                                int connected, u64 buttons,
                                int have_left_stick) {
  const uint32_t mapped = menu_pad_buttons(buttons, left_stick,
                                           have_left_stick);
  const int32_t x = connected ? left_stick->x : 0;
  const int32_t y = connected ? left_stick->y : 0;
  const int32_t up = y < 0 ? -y : 0;
  const int32_t down = y > 0 ? y : 0;
  const int32_t left = x < 0 ? -x : 0;
  const int32_t right = x > 0 ? x : 0;
  cobra_pad_set_input(mapped, up, down, left, right, connected);
}

static void emit_virtual_cursor_pad_input(int connected, u64 buttons,
                                          int cursor_context,
                                          ControllerProfile profile) {
  u64 reserved = HidNpadButton_A | HidNpadButton_ZL | HidNpadButton_ZR;
  if (profile != CONTROLLER_PROFILE_FULL)
    reserved |= HidNpadButton_R | HidNpadButton_AnySR;
  if (cursor_context == PES_VIRTUAL_CURSOR_PAUSE ||
      cursor_context == PES_VIRTUAL_CURSOR_GAMEPLAN ||
      cursor_context == PES_VIRTUAL_CURSOR_SET_PIECE_TAKER)
    reserved |= HidNpadButton_B;
  const uint32_t mapped = menu_pad_buttons(buttons & ~reserved, NULL, 0);
  cobra_pad_set_input(mapped, 0, 0, 0, 0, connected);
}

static void emit_replay_pad_input(int connected, uint32_t buttons) {
  cobra_pad_set_input(buttons, 0, 0, 0, 0, connected);
}

static uint64_t monotonic_ms(void) {
  return armTicksToNs(armGetSystemTick()) / 1000000ULL;
}

static void normalize_stick(const HidAnalogStickState *stick,
                            int connected, float *out_x, float *out_y) {
  if (!connected || (stick->x == 0 && stick->y == 0)) {
    *out_x = 0.0f;
    *out_y = 0.0f;
    return;
  }
  float x = connected ? (float)stick->x / (float)JOYSTICK_MAX : 0.0f;
  // Android's Y axis is positive downward; libnx is positive upward.
  float y = connected ? -(float)stick->y / (float)JOYSTICK_MAX : 0.0f;
  float magnitude = sqrtf(x * x + y * y);
  if (magnitude > 1.0f) {
    x /= magnitude;
    y /= magnitude;
    magnitude = 1.0f;
  }
  const float deadzone = 0.12f;
  if (magnitude <= deadzone) {
    x = 0.0f;
    y = 0.0f;
  } else {
    const float scale = (magnitude - deadzone) /
                        ((1.0f - deadzone) * magnitude);
    x *= scale;
    y *= scale;
  }

  *out_x = x;
  *out_y = y;
}

static int mobile_gameplay_context(int *out_mode) {
  const int mode = pes_mobile_control_active_mode();
  const int active = mode == PES_MOBILE_CONTROL_OFFENSE ||
                     mode == PES_MOBILE_CONTROL_DEFENSE;
  if (mode != previous_mobile_context_mode) {
    debugPrintf("input: mobile control context mode=%s\n",
                mode == PES_MOBILE_CONTROL_OFFENSE
                    ? "offense"
                    : mode == PES_MOBILE_CONTROL_DEFENSE ? "defense"
                                                         : "unknown");
    previous_mobile_context_mode = mode;
  }
  *out_mode = mode;
  return active;
}

static int surface_should_remain(uint64_t now_ms, uint64_t started_ms,
                                 int physical_held, uint64_t minimum_ms) {
  return physical_held || now_ms - started_ms < minimum_ms;
}

static void reset_virtual_surfaces(void) {
  memset(&pass_surface, 0, sizeof(pass_surface));
  memset(&through_surface, 0, sizeof(through_surface));
  memset(&shoot_surface, 0, sizeof(shoot_surface));
  memset(&pause_surface, 0, sizeof(pause_surface));
}

static int synthetic_context_changed(int context) {
  if (context == previous_synthetic_input_context)
    return 0;
  previous_synthetic_input_context = context;
  synthetic_input_generation++;
  reset_virtual_surfaces();
  replay_touch_requested = 0;
  previous_hid_buttons = 0;
  previous_hid_buttons_p2 = 0;
  previous_menu_buttons = 0;
  previous_menu_buttons_p2 = 0;
  previous_team_selector_buttons[0] = 0;
  previous_team_selector_buttons[1] = 0;
  compact_menu_tap_until_ms = 0;
  return 1;
}

static void append_virtual_gamepad_touches(FakeTouchState *desired,
                                           float axis_x, float axis_y,
                                           int connected, u64 buttons,
                                           int gameplay_active,
                                           int control_mode,
                                           const PesControllerSnapshot *ui,
                                           uint64_t now_ms) {
  const int b_held = connected && (buttons & HidNpadButton_B) != 0;
  const int x_held = connected && (buttons & HidNpadButton_X) != 0;
  const int y_held = connected && (buttons & HidNpadButton_Y) != 0;
  const int a_held = connected && (buttons & HidNpadButton_A) != 0;
  const int l_held = connected && (buttons & HidNpadButton_L) != 0;
  const int r_held = connected && (buttons & HidNpadButton_R) != 0;
  const int plus_held =
      connected &&
      (buttons & (HidNpadButton_Plus | HidNpadButton_Minus)) != 0;
  const int b_pressed = b_held && !(previous_hid_buttons & HidNpadButton_B);
  const int x_pressed = x_held && !(previous_hid_buttons & HidNpadButton_X);
  const int y_pressed = y_held && !(previous_hid_buttons & HidNpadButton_Y);
  const int a_pressed = a_held && !(previous_hid_buttons & HidNpadButton_A);
  const int l_pressed = l_held && !(previous_hid_buttons & HidNpadButton_L);
  const int plus_pressed = plus_held &&
      !(previous_hid_buttons &
        (HidNpadButton_Plus | HidNpadButton_Minus));
  const uint32_t setplay_options = ui ? ui->setplay_options : 0;
  const uint32_t setplay_context = ui ? ui->setplay_context : PES_SETPLAY_NONE;
  int x_is_context = 0;
  int y_is_context = 0;
  switch (setplay_context) {
  case PES_SETPLAY_GOAL_KICK:
  case PES_SETPLAY_CORNER:
    x_is_context = 1;
    y_is_context = 1;
    break;
  case PES_SETPLAY_FREE_KICK:
    // ZR owns the taker picker and X owns Switch View. Y must remain a
    // regular Shoot input so free kicks retain their normal kick control.
    x_is_context = 1;
    break;
  case PES_SETPLAY_THROW_IN:
    // Only ZR is reserved for Select Thrower.
    break;
  default:
    // During short native transition frames the semantic context may not yet
    // be published. Preserve the old option-based reservation as a fallback.
    x_is_context =
        (setplay_options & (PES_SETPLAY_OPTION_TEAM_UP |
                            PES_SETPLAY_OPTION_KICKER |
                            PES_SETPLAY_OPTION_SHORT_CORNER)) != 0;
    y_is_context =
        (setplay_options & PES_SETPLAY_OPTION_CAMERA) != 0;
    break;
  }

  if (!connected || !gameplay_active) {
    reset_virtual_surfaces();
    return;
  }

  const float stick_center_x = (float)screen_width * 0.15156f;
  const float stick_center_y = (float)screen_height * 0.80278f;
  // PES applies a fixed pixel threshold before its virtual stick leaves the
  // dead zone. A purely scaled 576p gesture tops out too early, so retain the
  // calibrated 720p travel distance while still scaling the stick center.
  const float stick_radius =
      fmaxf((float)screen_height * 0.10417f, 75.0f);
  const float pass_x = (float)screen_width * 0.76875f;
  const float pass_y = (float)screen_height * 0.86944f;
  const float through_x = (float)screen_width * 0.80000f;
  const float through_y = (float)screen_height * 0.64444f;
  const float shoot_x = (float)screen_width * 0.92500f;
  const float shoot_y = (float)screen_height * 0.58889f;
  const float dash_x = (float)screen_width * 0.91563f;
  const float dash_y = (float)screen_height * 0.85000f;
  const float pause_x = (float)screen_width * 0.95625f;
  const float pause_y = (float)screen_height * 0.06944f;
  // 160-DPI gameplay threshold is about 44 px for Cross at 720p. Keep the
  // gesture safely above it while avoiding the neighboring Through surface.
  const float cross_distance = (float)screen_height * 0.10000f;

  // Opening Pause changes the meaning and ownership of the complete mobile
  // touch surface. Never send the pause icon together with a held stick,
  // dash, or action button: release the gameplay fingers for one poll first,
  // then emit the isolated pause tap on the next poll.
  if (pause_surface.owner == VIRTUAL_SURFACE_NONE && plus_pressed) {
    memset(&pass_surface, 0, sizeof(pass_surface));
    memset(&through_surface, 0, sizeof(through_surface));
    memset(&shoot_surface, 0, sizeof(shoot_surface));
    pause_surface.owner = VIRTUAL_SURFACE_BUTTON;
    pause_surface.started_ms = now_ms;
    pause_surface.moved = 0;
    return;
  }
  if (pause_surface.owner == VIRTUAL_SURFACE_BUTTON) {
    if (!surface_should_remain(now_ms, pause_surface.started_ms, plus_held,
                               80)) {
      memset(&pause_surface, 0, sizeof(pause_surface));
      return;
    }
    if (!pause_surface.moved) {
      pause_surface.moved = 1;
      return;
    }
    touch_state_append(desired, FAKE_POINTER_PAUSE, pause_x, pause_y);
    return;
  }

  static float stick_target_x;
  static float stick_target_y;
  static uint64_t stick_target_ms;
  const int stick_requested = fabsf(axis_x) > 0.001f ||
                              fabsf(axis_y) > 0.001f;
  if (stick_requested) {
    if (touch_state_find(&active_touch_state, FAKE_POINTER_STICK) < 0) {
      stick_target_x = stick_center_x;
      stick_target_y = stick_center_y;
      stick_target_ms = now_ms;
    } else if (now_ms - stick_target_ms >= 12) {
      stick_target_x = stick_center_x + axis_x * stick_radius;
      stick_target_y = stick_center_y + axis_y * stick_radius;
      stick_target_ms = now_ms;
    }
    touch_state_append(desired, FAKE_POINTER_STICK, stick_target_x,
                       stick_target_y);
  }

  // Physical screen slots change meaning with possession. On offense this
  // lower-left action slot is Pass/Cross (B/A); on defense it is Switch (L1).
  // Keep a single owner so two controller buttons never place two fingers on
  // the same Android ButtonObject.
  if (pass_surface.owner == VIRTUAL_SURFACE_NONE) {
    if (control_mode == PES_MOBILE_CONTROL_OFFENSE && a_pressed) {
      pass_surface.owner = VIRTUAL_SURFACE_CROSS;
      pass_surface.started_ms = now_ms;
      pass_surface.moved = 0;
    } else if ((control_mode == PES_MOBILE_CONTROL_OFFENSE && b_pressed) ||
               (control_mode == PES_MOBILE_CONTROL_DEFENSE && l_pressed)) {
      pass_surface.owner = VIRTUAL_SURFACE_BUTTON;
      pass_surface.started_ms = now_ms;
    }
  }
  if (pass_surface.owner == VIRTUAL_SURFACE_BUTTON &&
      now_ms - pass_surface.started_ms >= 96)
    memset(&pass_surface, 0, sizeof(pass_surface));
  if (pass_surface.owner == VIRTUAL_SURFACE_CROSS) {
    if (now_ms - pass_surface.started_ms >= 40)
      pass_surface.moved = 1;
    if (!surface_should_remain(now_ms, pass_surface.started_ms, a_held, 120))
      memset(&pass_surface, 0, sizeof(pass_surface));
  }
  if (pass_surface.owner != VIRTUAL_SURFACE_NONE) {
    const float y = pass_surface.owner == VIRTUAL_SURFACE_CROSS &&
                            pass_surface.moved
                        ? pass_y - cross_distance
                        : pass_y;
    touch_state_append(desired, FAKE_POINTER_PASS, pass_x, y);
  }

  // The middle-left action slot is Through (X) on offense and Press (B) on
  // defense. Select its source button from the authoritative control mode.
  if (through_surface.owner == VIRTUAL_SURFACE_NONE) {
    if ((control_mode == PES_MOBILE_CONTROL_OFFENSE && x_pressed &&
         !x_is_context) ||
        (control_mode == PES_MOBILE_CONTROL_DEFENSE && b_pressed)) {
      through_surface.owner = VIRTUAL_SURFACE_BUTTON;
      through_surface.started_ms = now_ms;
    }
  }
  const int through_button_held =
      control_mode == PES_MOBILE_CONTROL_OFFENSE
          ? (x_held && !x_is_context)
          : b_held;
  if (through_surface.owner == VIRTUAL_SURFACE_BUTTON &&
      !surface_should_remain(now_ms, through_surface.started_ms,
                             through_button_held, 80))
    memset(&through_surface, 0, sizeof(through_surface));
  if (through_surface.owner != VIRTUAL_SURFACE_NONE)
    touch_state_append(desired, FAKE_POINTER_THROUGH, through_x, through_y);

  // The top-right action slot is Shoot (Y) on offense and Tackle (A) on
  // defense. Tackle is a normal press in this Classic-control layout; the old
  // forced swipe was the reason A could select the wrong defensive action.
  if (shoot_surface.owner == VIRTUAL_SURFACE_NONE) {
    if ((control_mode == PES_MOBILE_CONTROL_OFFENSE && y_pressed &&
         !y_is_context) ||
        (control_mode == PES_MOBILE_CONTROL_DEFENSE && a_pressed)) {
      shoot_surface.owner = VIRTUAL_SURFACE_BUTTON;
      shoot_surface.started_ms = now_ms;
    }
  }
  const int shoot_button_held =
      control_mode == PES_MOBILE_CONTROL_OFFENSE
          ? (y_held && !y_is_context)
          : a_held;
  if (shoot_surface.owner == VIRTUAL_SURFACE_BUTTON &&
      !surface_should_remain(now_ms, shoot_surface.started_ms,
                             shoot_button_held, 80))
    memset(&shoot_surface, 0, sizeof(shoot_surface));
  if (shoot_surface.owner != VIRTUAL_SURFACE_NONE)
    touch_state_append(desired, FAKE_POINTER_SHOOT, shoot_x, shoot_y);

  if (r_held)
    touch_state_append(desired, FAKE_POINTER_DASH, dash_x, dash_y);

}

// Native gameplay intentionally has no virtual action buttons, but Pause is
// a frontend event rather than a football action. Queue one stock pause event
// from either local controller; no hidden touch target is involved.
static void append_native_pause_touch(FakeTouchState *desired,
                                      int connected_p1, u64 buttons_p1,
                                      u64 previous_p1,
                                      int connected_p2, u64 buttons_p2,
                                      u64 previous_p2,
                                      uint64_t now_ms) {
  (void)desired;
  (void)now_ms;
  const u64 pause_buttons = HidNpadButton_Plus | HidNpadButton_Minus;
  const int pressed_p1 =
      connected_p1 && ((buttons_p1 & ~previous_p1) & pause_buttons);
  const int pressed_p2 =
      connected_p2 && ((buttons_p2 & ~previous_p2) & pause_buttons);
  // If both edges arrive in one poll, P1 wins deterministically. Otherwise
  // preserve the exact pad that generated the pause request so its controller
  // owns the pause cursor and can close it with B.
  if (pressed_p1)
    pes_controller_pause_request_for_pad(0);
  else if (pressed_p2)
    pes_controller_pause_request_for_pad(1);
}

static void append_menu_controller_tap(FakeTouchState *desired, int a_pressed,
                                        uint64_t now_ms) {
  // Custom main-menu actions must not depend on native touch hit-testing or
  // a hidden tutorial dialog accepting a synthetic tap. Keep the launch
  // prompt on its original touch route; custom pages dispatch exactly once.
  if (pes_main_menu_controller_active() &&
      !pes_controller_start_prompt(NULL, NULL)) {
    if (a_pressed)
      pes_controller_menu_tap(0.0f, 0.0f);
    return;
  }
  static uint64_t tap_until_ms;
  static uint32_t generation_seen;
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    tap_until_ms = 0;
  }
  if (a_pressed && tap_until_ms <= now_ms)
    tap_until_ms = now_ms + 90;
  if (tap_until_ms <= now_ms)
    return;

  float normalized_x = 0.0f;
  float normalized_y = 0.0f;
  if (pes_controller_menu_touch_target(&normalized_x, &normalized_y))
    touch_state_append(desired, FAKE_POINTER_MENU,
                       normalized_x * (float)screen_width,
                       normalized_y * (float)screen_height);
}

static void append_menu_controller_back(FakeTouchState *desired,
                                         int b_pressed, uint64_t now_ms) {
  static uint64_t back_until_ms;
  static uint32_t generation_seen;
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    back_until_ms = 0;
  }
  if (b_pressed && back_until_ms <= now_ms) {
    back_until_ms = now_ms + 90;
  }
  if (back_until_ms <= now_ms)
    return;

  float normalized_x = 0.0f;
  float normalized_y = 0.0f;
  if (pes_controller_menu_back_target(&normalized_x, &normalized_y))
    touch_state_append(desired, FAKE_POINTER_MENU_BACK,
                       normalized_x * (float)screen_width,
                       normalized_y * (float)screen_height);
}

static void append_menu_controller_scroll(FakeTouchState *desired,
                                           uint64_t now_ms) {
  static uint64_t scroll_started_ms;
  static int scroll_direction;
  static uint32_t generation_seen;
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    scroll_started_ms = 0;
    scroll_direction = 0;
  }
  // A gesture lasts several poll frames. Ask the controller bridge for the
  // next logical row only when the previous synthetic swipe has completed;
  // otherwise a multi-step custom popup scroll would consume all requests in
  // the first frame.
  const int request = scroll_started_ms == 0
                          ? pes_controller_menu_scroll_request()
                          : 0;
  if (request && scroll_started_ms == 0) {
    scroll_started_ms = now_ms;
    scroll_direction = request;
  }
  if (!scroll_started_ms)
    return;
  const uint64_t elapsed = now_ms - scroll_started_ms;
  if (elapsed >= 180) {
    scroll_started_ms = 0;
    return;
  }
  const float t = (float)elapsed / 180.0f;
  // Move roughly one visible row per D-pad press. The old .43 viewport
  // sweep made the native list skip several leagues at a time.
  const float start_y = scroll_direction > 0 ? 0.72f : 0.30f;
  const float end_y = scroll_direction > 0 ? 0.61f : 0.41f;
  const float y = (start_y + (end_y - start_y) * t) * (float)screen_height;
  touch_state_append(desired, FAKE_POINTER_MENU_SCROLL,
                     (float)screen_width * 0.50f, y);
}

static void append_virtual_cursor_controller(FakeTouchState *desired,
                                             float axis_x, float axis_y,
                                             int connected, u64 buttons,
                                             u64 previous_buttons,
                                             uint64_t now_ms, int cursor_context,
                                             ControllerProfile profile) {
  static int previous_result_stick_x, previous_result_stick_y;
  static uint64_t cursor_previous_ms;
  static uint64_t play_until_ms;
  static uint64_t back_until_ms;
  static uint32_t generation_seen;
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    cursor_previous_ms = 0;
    play_until_ms = 0;
    back_until_ms = 0;
  }
  float cursor_x = 0.5f;
  float cursor_y = 0.45f;
  if (!pes_controller_gameplan_cursor_position(&cursor_x, &cursor_y)) {
    cursor_previous_ms = 0;
    play_until_ms = 0;
    back_until_ms = 0;
    return;
  }

  uint64_t elapsed_ms = cursor_previous_ms ? now_ms - cursor_previous_ms : 0;
  if (elapsed_ms > 40)
    elapsed_ms = 40;
  cursor_previous_ms = now_ms;
  if (connected && elapsed_ms && screen_width > 0 && screen_height > 0) {
    const float cursor_speed = 780.0f;
    cursor_x += axis_x * cursor_speed * (float)elapsed_ms /
                (1000.0f * (float)screen_width);
    cursor_y += axis_y * cursor_speed * (float)elapsed_ms /
                (1000.0f * (float)screen_height);
    pes_controller_gameplan_cursor_set(cursor_x, cursor_y);
    pes_controller_gameplan_cursor_position(&cursor_x, &cursor_y);
  }

  const int a_pressed = connected && (buttons & HidNpadButton_A) != 0 &&
                        (previous_buttons & HidNpadButton_A) == 0;
  const int pre_match_gameplan =
      cursor_context == PES_VIRTUAL_CURSOR_GAMEPLAN &&
      !pes_controller_gameplan_pause_route();
  const u64 single_click_button =
      profile == CONTROLLER_PROFILE_FULL
          ? 0
          : (HidNpadButton_R | HidNpadButton_AnySR);
  const int cursor_held = connected &&
                          ((buttons & (HidNpadButton_ZL |
                                       HidNpadButton_ZR |
                                       single_click_button)) != 0 ||
                           ((cursor_context == PES_VIRTUAL_CURSOR_PAUSE ||
                             (cursor_context == PES_VIRTUAL_CURSOR_GAMEPLAN &&
                              !pre_match_gameplan)) &&
                            (buttons & HidNpadButton_A) != 0));
  const int b_pressed = connected && (buttons & HidNpadButton_B) != 0 &&
                        (previous_buttons & HidNpadButton_B) == 0;
  if (b_pressed && back_until_ms <= now_ms) {
    if (cursor_context == PES_VIRTUAL_CURSOR_PAUSE)
      pes_controller_pause_back_request();
    if (cursor_context == PES_VIRTUAL_CURSOR_PAUSE ||
        cursor_context == PES_VIRTUAL_CURSOR_GAMEPLAN ||
        cursor_context == PES_VIRTUAL_CURSOR_SET_PIECE_TAKER)
      back_until_ms = now_ms + 90;
  }
  const int back_active = back_until_ms > now_ms;

  const int result_context = cursor_context == PES_VIRTUAL_CURSOR_HALF_TIME ||
                             cursor_context == PES_VIRTUAL_CURSOR_HALF_PREVIEW ||
                             cursor_context == PES_VIRTUAL_CURSOR_FULL_TIME;
  // With a custom result surface up, the cards own A and the D-pad. Without one
  // the original native footer routing stays in place.
  const int result_handoff = pes_controller_match_result_handoff() != 0;
  const int result_skin =
      result_context && !result_handoff &&
      pes_controller_match_result_skin() != PES_MATCH_RESULT_SURFACE_NONE;
  if (b_pressed && result_context && !result_handoff)
    pes_controller_result_input(PES_PAUSE_INPUT_BACK);
  if (a_pressed && !result_handoff &&
      (cursor_context == PES_VIRTUAL_CURSOR_FULL_TIME || result_skin))
    pes_controller_result_input(PES_PAUSE_INPUT_DECIDE);
  if (result_skin && connected) {
    const u64 result_pressed = buttons & ~previous_buttons;
    if (result_pressed & HidNpadButton_Left)
      pes_controller_result_input(PES_PAUSE_INPUT_LEFT);
    else if (result_pressed & HidNpadButton_Right)
      pes_controller_result_input(PES_PAUSE_INPUT_RIGHT);
    else if (result_pressed & HidNpadButton_Up)
      pes_controller_result_input(PES_PAUSE_INPUT_UP);
    else if (result_pressed & HidNpadButton_Down)
      pes_controller_result_input(PES_PAUSE_INPUT_DOWN);
    // Result pages must also be navigable with the physical stick.  Treat a
    // newly-entered cardinal direction as one D-pad press; the existing
    // repeat timer in the menu loop handles held sticks without flooding it.
    const int stick_x = (int)(axis_x * JOYSTICK_MAX);
    const int stick_y = (int)(-axis_y * JOYSTICK_MAX);
    const int stick_threshold = JOYSTICK_MAX / 3;
    if (stick_x < -stick_threshold && previous_result_stick_x >= -stick_threshold)
      pes_controller_result_input(PES_PAUSE_INPUT_LEFT);
    else if (stick_x > stick_threshold && previous_result_stick_x <= stick_threshold)
      pes_controller_result_input(PES_PAUSE_INPUT_RIGHT);
    else if (stick_y > stick_threshold && previous_result_stick_y <= stick_threshold)
      pes_controller_result_input(PES_PAUSE_INPUT_UP);
    else if (stick_y < -stick_threshold && previous_result_stick_y >= -stick_threshold)
      pes_controller_result_input(PES_PAUSE_INPUT_DOWN);
    previous_result_stick_x = stick_x;
    previous_result_stick_y = stick_y;
  }

  if (cursor_held && !back_active)
    touch_state_append(desired, FAKE_POINTER_GAMEPLAN_CURSOR,
                       cursor_x * (float)screen_width,
                       cursor_y * (float)screen_height);

  // The native kicker list has no reliable full-JoyCon footer on every
  // mobile build. A confirms the currently highlighted card directly under
  // the virtual cursor; B remains the Back action and ZL/ZR keep drag mode.
  if (a_pressed && cursor_context == PES_VIRTUAL_CURSOR_SET_PIECE_TAKER &&
      !back_active && play_until_ms <= now_ms) {
    play_until_ms = now_ms + 90;
    touch_state_append(desired, FAKE_POINTER_GAMEPLAN_PLAY,
                       cursor_x * (float)screen_width,
                       cursor_y * (float)screen_height);
  }

  if (a_pressed && play_until_ms <= now_ms &&
      !result_skin && !result_handoff && !result_context &&
      cursor_context != PES_VIRTUAL_CURSOR_PAUSE &&
      cursor_context != PES_VIRTUAL_CURSOR_SET_PIECE_TAKER &&
      cursor_context != PES_VIRTUAL_CURSOR_FULL_TIME &&
      (cursor_context != PES_VIRTUAL_CURSOR_GAMEPLAN ||
       pre_match_gameplan))
    play_until_ms = now_ms + 90;
  if (back_active && (cursor_context == PES_VIRTUAL_CURSOR_GAMEPLAN ||
                      cursor_context == PES_VIRTUAL_CURSOR_SET_PIECE_TAKER))
    touch_state_append(desired, FAKE_POINTER_GAMEPLAN_PLAY,
                       0.055f * (float)screen_width,
                       0.944f * (float)screen_height);
  else if (!back_active && play_until_ms > now_ms)
    touch_state_append(desired, FAKE_POINTER_GAMEPLAN_PLAY,
                       0.865f * (float)screen_width,
                       0.944f * (float)screen_height);
}

static void append_pause_camera_swipe(FakeTouchState *desired,
                                      int connected, u64 buttons,
                                      u64 previous_buttons,
                                      uint64_t now_ms) {
  static uint64_t until_ms;
  static float start_x;
  static float end_x;
  static uint32_t generation_seen;
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    until_ms = 0;
  }
  if (!connected || !pes_controller_pause_camera_active()) {
    until_ms = 0;
    return;
  }
  const u64 pressed = buttons & ~previous_buttons;
  if (pressed & (HidNpadButton_Left | HidNpadButton_Right)) {
    // Keep the virtual gesture and the visible page indicator aligned with
    // the D-pad direction.
    const int right = (pressed & HidNpadButton_Right) != 0;
    start_x = right ? 0.18f : 0.48f;
    end_x = right ? 0.48f : 0.18f;
    until_ms = now_ms + 220;
  }
  if (until_ms > now_ms) {
    const float progress =
        1.0f - (float)(until_ms - now_ms) / 220.0f;
    const float x = start_x + (end_x - start_x) * progress;
    touch_state_append(desired, FAKE_POINTER_CAMERA,
                       x * (float)screen_width, 0.52f * (float)screen_height);
  }
}

static int single_joy_setplay_chord_claim(uint32_t pad,
                                          ControllerProfile profile,
                                          int connected, u64 buttons,
                                          u64 previous_buttons) {
  static uint32_t generation_seen;
  static uint8_t fired[2];
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    memset(fired, 0, sizeof(fired));
  }
  if (pad > 1 || profile == CONTROLLER_PROFILE_FULL || !connected)
    return 0;
  const u64 left = HidNpadButton_L | HidNpadButton_AnySL;
  const u64 right = HidNpadButton_R | HidNpadButton_AnySR;
  if (!(buttons & left) || !(buttons & right)) {
    fired[pad] = 0;
    return 0;
  }
  if (fired[pad] ||
      ((previous_buttons & left) && (previous_buttons & right)))
    return 0;
  fired[pad] = 1;
  return 1;
}

static int single_joy_setplay_chord_held(ControllerProfile profile, u64 buttons) {
  if (profile == CONTROLLER_PROFILE_FULL)
    return 0;
  const u64 chord = HidNpadButton_L | HidNpadButton_AnySL |
                    HidNpadButton_R | HidNpadButton_AnySR;
  const u64 left = HidNpadButton_L | HidNpadButton_AnySL;
  const u64 right = HidNpadButton_R | HidNpadButton_AnySR;
  return (buttons & left) && (buttons & right) && (buttons & chord);
}

static void queue_native_setplay_action(const PesControllerSnapshot *ui,
                                        uint32_t pad,
                                        ControllerProfile profile,
                                        int connected, u64 buttons,
                                        u64 previous_buttons) {
  if (!ui || !connected ||
      ui->surface != PES_CONTROLLER_SURFACE_SETPLAY)
    return;
  const u64 pressed = buttons & ~previous_buttons;
  uint32_t action = 0;
  if (single_joy_setplay_chord_claim(pad, profile, connected, buttons,
                                     previous_buttons)) {
    if ((ui->setplay_context == PES_SETPLAY_CORNER ||
         ui->setplay_context == PES_SETPLAY_FREE_KICK) &&
        (ui->setplay_button_mask &
         (1u << PES_SETPLAY_BUTTON_SET_PIECE_TAKER)))
      action = PES_SETPLAY_BUTTON_SET_PIECE_TAKER;
    else if (ui->setplay_context == PES_SETPLAY_THROW_IN &&
             (ui->setplay_button_mask &
              (1u << PES_SETPLAY_BUTTON_SELECT_THROWER)))
      action = PES_SETPLAY_BUTTON_SELECT_THROWER;
  }
  switch (ui->setplay_context) {
  case PES_SETPLAY_GOAL_KICK:
    if (!action && (pressed & HidNpadButton_Y))
      action = PES_SETPLAY_BUTTON_POSITION_SHIFT;
    else if (!action && (pressed & HidNpadButton_X))
      action = PES_SETPLAY_BUTTON_SWITCH_VIEW;
    break;
  case PES_SETPLAY_CORNER:
    if (!action && profile == CONTROLLER_PROFILE_FULL &&
        (pressed & HidNpadButton_ZR))
      action = PES_SETPLAY_BUTTON_SET_PIECE_TAKER;
    else if (!action && (pressed & HidNpadButton_X))
      action = PES_SETPLAY_BUTTON_SHORT_CORNER;
    else if (!action && (pressed & HidNpadButton_Y))
      action = PES_SETPLAY_BUTTON_SWITCH_VIEW;
    break;
  case PES_SETPLAY_FREE_KICK:
    if (!action && profile == CONTROLLER_PROFILE_FULL &&
        (pressed & HidNpadButton_ZR))
      action = PES_SETPLAY_BUTTON_SET_PIECE_TAKER;
    else if (!action && (pressed & HidNpadButton_X))
      action = PES_SETPLAY_BUTTON_SWITCH_VIEW;
    break;
  case PES_SETPLAY_THROW_IN:
    if (!action && profile == CONTROLLER_PROFILE_FULL &&
        (pressed & HidNpadButton_ZR))
      action = PES_SETPLAY_BUTTON_SELECT_THROWER;
    break;
  default:
    break;
  }
  if (action && (ui->setplay_button_mask & (1u << action)))
    pes_controller_setplay_request(action, ui->generation);
}

#include "corner_tactics_hid.inc"

static void queue_native_lab_setplay_action(const PesControllerSnapshot *ui,
                                            uint32_t pad, int connected,
                                            u64 buttons,
                                            u64 previous_buttons,
                                            ControllerProfile profile) {
  if (!ui || !connected ||
      ui->surface != PES_CONTROLLER_SURFACE_SETPLAY)
    return;
  const u64 pressed = buttons & ~previous_buttons;
  const int chord = single_joy_setplay_chord_claim(
      pad, profile, connected, buttons, previous_buttons);
  const int full_selector =
      profile == CONTROLLER_PROFILE_FULL && (pressed & HidNpadButton_Right);
  if (!chord && !full_selector)
    return;
  if ((ui->setplay_context == PES_SETPLAY_CORNER ||
       ui->setplay_context == PES_SETPLAY_FREE_KICK) &&
      (ui->setplay_button_mask &
       (1u << PES_SETPLAY_BUTTON_SET_PIECE_TAKER)))
    pes_controller_setplay_request_for_pad(
        PES_SETPLAY_BUTTON_SET_PIECE_TAKER, ui->generation, pad);
  else if (ui->setplay_context == PES_SETPLAY_THROW_IN &&
           (ui->setplay_button_mask &
            (1u << PES_SETPLAY_BUTTON_SELECT_THROWER)))
    pes_controller_setplay_request_for_pad(
        PES_SETPLAY_BUTTON_SELECT_THROWER, ui->generation, pad);
}

// A foul penalty still exposes ButtonSetplay's native taker action, but the
// normal set-play branch is intentionally bypassed while the two penalty
// roles are active. Route D-pad Right from the kicker's own pad so a keeper's
// stick/buttons can never open or confirm the kicker selector by accident.
static void queue_native_penalty_action(const PesControllerSnapshot *ui,
                                        uint32_t pad, int connected, u64 buttons,
                                        u64 previous_buttons, uint32_t role,
                                        ControllerProfile profile) {
  if (!ui || !connected || role != PES_PENALTY_KICKER)
    return;
  const u64 pressed = buttons & ~previous_buttons;
  const int chord = single_joy_setplay_chord_claim(
      pad, profile, connected, buttons, previous_buttons);
  const int full_selector =
      profile == CONTROLLER_PROFILE_FULL && (pressed & HidNpadButton_Right);
  if ((!chord && !full_selector) ||
      ui->surface != PES_CONTROLLER_SURFACE_SETPLAY ||
      !(ui->setplay_button_mask &
        (1u << PES_SETPLAY_BUTTON_SET_PIECE_TAKER)))
    return;
  pes_controller_setplay_request_for_pad(
      PES_SETPLAY_BUTTON_SET_PIECE_TAKER, ui->generation, pad);
}

static void queue_set_piece_selector_input(int connected, u64 buttons,
                                           u64 previous_buttons,
                                           float axis_x, float axis_y,
                                           uint64_t now_ms) {
  static uint32_t generation_seen;
  static uint32_t held_direction;
  static uint64_t repeat_at_ms;
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    held_direction = 0;
    repeat_at_ms = 0;
  }
  if (!connected) {
    held_direction = 0;
    repeat_at_ms = 0;
    return;
  }

  const u64 pressed = buttons & ~previous_buttons;
  if (pressed & HidNpadButton_B) {
    held_direction = 0;
    repeat_at_ms = 0;
    pes_controller_set_piece_selector_input(PES_PAUSE_INPUT_BACK);
    return;
  }
  if (pressed & HidNpadButton_A) {
    held_direction = 0;
    repeat_at_ms = 0;
    pes_controller_set_piece_selector_input(PES_PAUSE_INPUT_DECIDE);
    return;
  }

  uint32_t direction = 0;
  const u64 vertical = buttons & (HidNpadButton_Up | HidNpadButton_Down);
  if (vertical == HidNpadButton_Up)
    direction = PES_PAUSE_INPUT_UP;
  else if (vertical == HidNpadButton_Down)
    direction = PES_PAUSE_INPUT_DOWN;
  else {
    const float threshold = 0.55f;
    if (fabsf(axis_y) >= fabsf(axis_x) && axis_y <= -threshold)
      direction = PES_PAUSE_INPUT_UP;
    else if (fabsf(axis_y) >= fabsf(axis_x) && axis_y >= threshold)
      direction = PES_PAUSE_INPUT_DOWN;
  }

  if (!direction) {
    held_direction = 0;
    repeat_at_ms = 0;
    return;
  }
  if (direction != held_direction) {
    held_direction = direction;
    repeat_at_ms = now_ms + 280;
    pes_controller_set_piece_selector_input(direction);
  } else if (now_ms >= repeat_at_ms) {
    repeat_at_ms = now_ms + 110;
    pes_controller_set_piece_selector_input(direction);
  }
}

static uint32_t append_replay_controller(FakeTouchState *desired,
                                         int connected, u64 buttons,
                                         u64 previous_buttons,
                                         uint64_t now_ms) {
  (void)desired;
  static uint64_t skip_until_ms;
  static uint32_t generation_seen;
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    skip_until_ms = 0;
  }

  replay_touch_requested = 0;
  if (!connected) {
    skip_until_ms = 0;
    return 0;
  }

  const u64 pressed = buttons & ~previous_buttons;
  if (pressed && skip_until_ms <= now_ms) {
    skip_until_ms = now_ms + 90;
    pes_controller_story_replay_skip_request();
    pes_controller_replay_feedback_set(
        (pressed & HidNpadButton_A) ? PES_REPLAY_FEEDBACK_A_SKIP
                                   : PES_REPLAY_FEEDBACK_SKIP);
  }
  return skip_until_ms > now_ms ? (1u << 25) : 0;
}

static uint32_t append_goal_demo_controller(int connected, u64 buttons,
                                            u64 previous_buttons,
                                            int player_goal,
                                            int helper_visible,
                                            uint64_t now_ms) {
  static uint64_t skip_until_ms;
  static uint32_t generation_seen;
  if (generation_seen != synthetic_input_generation) {
    generation_seen = synthetic_input_generation;
    skip_until_ms = 0;
  }
  replay_touch_requested = 0;
  // The broad GoalDemo surface intentionally spans short UI hand-offs, but
  // native ButtonGoalPerformance::NeedDisp is the authority for whether A/B
  // can be acted on. Do not accept a hidden input during either black frame.
  if (!connected || !helper_visible)
    return 0;

  const u64 pressed = buttons & ~previous_buttons;
  if ((pressed & HidNpadButton_B) && skip_until_ms <= now_ms) {
    // Queue ButtonGoalPerformance's exact native Skip event. Cobra button 25
    // remains a native (non-touch) fallback for skip-only demo variants.
    skip_until_ms = now_ms + 90;
    pes_controller_goal_demo_request(PES_GOAL_DEMO_ACTION_SKIP);
    pes_controller_demo_skip_request();
    pes_controller_goal_demo_consume();
    pes_controller_replay_feedback_set(PES_REPLAY_FEEDBACK_B_SKIP);
  } else if (player_goal && (pressed & HidNpadButton_A)) {
    pes_controller_goal_demo_request(PES_GOAL_DEMO_ACTION_CELEBRATE);
    pes_controller_goal_demo_consume();
    pes_controller_replay_feedback_set(
        PES_REPLAY_FEEDBACK_GOAL_CELEBRATION);
  }
  return skip_until_ms > now_ms ? (1u << 25) : 0;
}

static uint32_t append_cinematic_skip_controller(FakeTouchState *desired,
                                                 int connected, u64 buttons,
                                                 u64 previous_buttons,
                                                 uint64_t now_ms) {
  (void)desired;
  (void)now_ms;
  static uint32_t ceremony_generation, ceremony_phase;
  static int ceremony_released;
  const uint32_t phase = pes_controller_ceremony_input_state();
  if (ceremony_generation != synthetic_input_generation || ceremony_phase != phase) {
    ceremony_generation = synthetic_input_generation;
    ceremony_phase = phase;
    ceremony_released = 0;
  }
  replay_touch_requested = 0;
  if (!connected) {
    ceremony_released = 0;
    return 0;
  }
  u64 pressed = buttons & ~previous_buttons;
  if (phase != PES_CEREMONY_INPUT_NONE) {
    /* HID includes synthesized stick directions and controller-status bits.
     * A Cup ceremony requires a released, intentional face/Plus press AFTER
     * native StartDemoEvent. Loading/held transition input cannot cancel it. */
    const u64 skip_buttons = HidNpadButton_A | HidNpadButton_B |
        HidNpadButton_X | HidNpadButton_Y | HidNpadButton_Plus;
    if (phase != PES_CEREMONY_INPUT_PLAYING) return 0;
    if (!ceremony_released) {
      if (!(buttons & skip_buttons)) ceremony_released = 1;
      return 0;
    }
    pressed &= skip_buttons;
  }
  if (pressed) {
    pes_controller_demo_skip_request();
    pes_controller_replay_feedback_set(
        (pressed & HidNpadButton_A) ? PES_REPLAY_FEEDBACK_A_SKIP
                                   : PES_REPLAY_FEEDBACK_SKIP);
  }
  return 0;
}

typedef struct {
  uint32_t generation_seen;
  uint64_t swipe_started_ms;
  uint64_t swipe_until_ms;
  float swipe_start_x;
  float swipe_start_y;
  float swipe_end_x;
  float swipe_end_y;
  int keeper_stick_armed;
} PenaltyGestureState;

static void append_penalty_controller(FakeTouchState *desired, uint32_t pad,
                                      int connected, u64 buttons,
                                      u64 previous_buttons,
                                      float left_x, float left_y,
                                      float right_x, float right_y,
                                      uint32_t role, uint64_t now_ms) {
  (void)right_x;
  (void)right_y;
  static PenaltyGestureState states[2] = {
      {.keeper_stick_armed = 1}, {.keeper_stick_armed = 1}};
  if (pad > 1)
    return;
  PenaltyGestureState *state = &states[pad];
  if (state->generation_seen != synthetic_input_generation) {
    memset(state, 0, sizeof(*state));
    state->generation_seen = synthetic_input_generation;
    state->keeper_stick_armed = 1;
  }
  if (!connected || role == PES_PENALTY_NONE) {
    state->swipe_started_ms = 0;
    state->swipe_until_ms = 0;
    state->keeper_stick_armed = 1;
    return;
  }

  const u64 pressed = buttons & ~previous_buttons;
  float direction_x = 0.0f;
  float direction_y = -1.0f;
  int begin_swipe = 0;
  if (role == PES_PENALTY_KICKER &&
      (pressed & HidNpadButton_Y) && state->swipe_until_ms <= now_ms) {
    const float magnitude = sqrtf(left_x * left_x + left_y * left_y);
    if (magnitude >= 0.20f) {
      direction_x = left_x / magnitude;
      direction_y = left_y / magnitude;
    }
    begin_swipe = 1;
  } else if (role == PES_PENALTY_GOALKEEPER) {
    const float magnitude = sqrtf(left_x * left_x + left_y * left_y);
    if (magnitude <= 0.24f)
      state->keeper_stick_armed = 1;
    if (state->keeper_stick_armed && magnitude >= 0.55f &&
        state->swipe_until_ms <= now_ms) {
      direction_x = left_x / magnitude;
      direction_y = left_y / magnitude;
      state->keeper_stick_armed = 0;
      begin_swipe = 1;
    }
  }

  if (begin_swipe) {
    // ScreenTap has no controller id. Claim the role for the short gesture
    // window so the other local penalty unit cannot consume this same event.
    pes_controller_penalty_touch_owner_set(pad, role);
    // MobilePenaltyKick consumes ScreenTapInfo ButtonKind 0x10 and derives
    // both target height/side and goalkeeper saving angle from the gesture.
    // The kicker listens on the tutorial's right-hand gesture area.  The
    // goalkeeper variant is different: its native hit test requires DOWN to
    // begin on the goalkeeper model before the directional flick.
    if (role == PES_PENALTY_GOALKEEPER) {
      state->swipe_start_x = 0.50f;
      state->swipe_start_y = 0.40f;
      state->swipe_end_x = fmaxf(
          0.20f, fminf(0.80f, state->swipe_start_x + direction_x * 0.30f));
      state->swipe_end_y = fmaxf(
          0.12f, fminf(0.76f, state->swipe_start_y + direction_y * 0.32f));
    } else {
      state->swipe_start_x = 0.78f;
      state->swipe_start_y = 0.72f;
      state->swipe_end_x = fmaxf(
          0.56f, fminf(0.96f, state->swipe_start_x + direction_x * 0.22f));
      state->swipe_end_y = fmaxf(
          0.20f, fminf(0.90f, state->swipe_start_y + direction_y * 0.34f));
    }
    state->swipe_started_ms = now_ms;
    state->swipe_until_ms = now_ms + 170;
  }

  if (state->swipe_until_ms > now_ms) {
    const uint64_t elapsed = now_ms - state->swipe_started_ms;
    // A short stationary DOWN makes the subsequent MOVE a deterministic
    // native swipe instead of a one-frame tap on slower hardware frames.
    const float progress =
        elapsed <= 24 ? 0.0f
                      : fminf(1.0f, (float)(elapsed - 24) / 120.0f);
    const float x = state->swipe_start_x +
                    (state->swipe_end_x - state->swipe_start_x) * progress;
    const float y = state->swipe_start_y +
                    (state->swipe_end_y - state->swipe_start_y) * progress;
    touch_state_append(desired, pad == 1 ? FAKE_POINTER_PENALTY_P2
                                         : FAKE_POINTER_PENALTY_P1,
                       x * (float)screen_width, y * (float)screen_height);
  }
}

#ifdef DEBUG_LOG
static void log_controller_input(const HidAnalogStickState *stick,
                                 int connected, u64 buttons, float x,
                                 float y, int gameplay_active,
                                 int control_mode) {
  static u64 previous_buttons;
  static unsigned int input_log_count;
  const int changed = !previous_left_axis_valid ||
                      fabsf(x - previous_left_axis_x) >= 0.04f ||
                      fabsf(y - previous_left_axis_y) >= 0.04f ||
                      buttons != previous_buttons;
  if (changed && input_log_count < 192) {
    input_log_count++;
    debugPrintf("input: virtual gamepad hid=0x%llx stick=%d,%d "
                "axis=%.3f,%.3f connected=%d gameplay=%d mode=%d\n",
                (unsigned long long)buttons, connected ? stick->x : 0,
                connected ? stick->y : 0, x, y, connected,
                gameplay_active, control_mode);
  }
  previous_left_axis_x = x;
  previous_left_axis_y = y;
  previous_left_axis_valid = 1;
  previous_buttons = buttons;
}
#endif

static void disable_native_pad_bridge(void) {
  // PES Mobile consumes Android/native-pad events before its touch ThinkUnits.
  // Keep the old diagnostic hook inert so the original mobile cursor remains
  // on the touchscreen route used by the virtual controller below.
  cobra_pad_clear_native_inputs();
}

#if 0
// Retained as documentation of the rejected global native-pad mapping.
static void emit_cobra_pad_input(const HidAnalogStickState *stick,
                                 int connected, u64 buttons) {

  // Cobra's raw layout is positional: bottom/top/left/right are bits 0/3/2/1.
  // This gives the requested Switch mapping while leaving offense/defense
  // context to PES: B=Pass, X=Through, Y=Shoot, A=Cross/Sliding.
  uint32_t cobra_buttons = 0;
  if (buttons & HidNpadButton_B)      cobra_buttons |= 1u << 0;
  if (buttons & HidNpadButton_A)      cobra_buttons |= 1u << 1;
  if (buttons & HidNpadButton_Y)      cobra_buttons |= 1u << 2;
  if (buttons & HidNpadButton_X)      cobra_buttons |= 1u << 3;
  if (buttons & HidNpadButton_L)      cobra_buttons |= 1u << 4;
  if (buttons & HidNpadButton_ZL)     cobra_buttons |= 1u << 5;
  if (buttons & HidNpadButton_StickL) cobra_buttons |= 1u << 6;
  if (buttons & HidNpadButton_R)      cobra_buttons |= 1u << 7;
  if (buttons & HidNpadButton_ZR)     cobra_buttons |= 1u << 8;
  if (buttons & HidNpadButton_StickR) cobra_buttons |= 1u << 9;
  if (buttons & HidNpadButton_Up)     cobra_buttons |= 1u << 10;
  if (buttons & HidNpadButton_Down)   cobra_buttons |= 1u << 11;
  if (buttons & HidNpadButton_Left)   cobra_buttons |= 1u << 12;
  if (buttons & HidNpadButton_Right)  cobra_buttons |= 1u << 13;
  if (buttons & HidNpadButton_Plus)   cobra_buttons |= 1u << 14;
  if (buttons & HidNpadButton_Minus)  cobra_buttons |= 1u << 15;

  const int32_t up = y < 0.0f ? (int32_t)(-y * 32767.0f + 0.5f) : 0;
  const int32_t down = y > 0.0f ? (int32_t)(y * 32767.0f + 0.5f) : 0;
  const int32_t left = x < 0.0f ? (int32_t)(-x * 32767.0f + 0.5f) : 0;
  const int32_t right = x > 0.0f ? (int32_t)(x * 32767.0f + 0.5f) : 0;
  cobra_pad_set_input(cobra_buttons, up, down, left, right, connected);

  static uint32_t previous_cobra_buttons;
  static unsigned int input_log_count;
  const int changed = !previous_left_axis_valid ||
                      fabsf(x - previous_left_axis_x) >= 0.002f ||
                      fabsf(y - previous_left_axis_y) >= 0.002f ||
                      cobra_buttons != previous_cobra_buttons;
  if (changed && input_log_count < 48) {
    input_log_count++;
    debugPrintf("input: cobra pad hid=0x%llx mask=0x%x "
                "stick=%d,%d axis=%.3f,%.3f raw=%d,%d,%d,%d "
                "connected=%d\n",
                (unsigned long long)buttons, cobra_buttons,
                connected ? stick->x : 0, connected ? stick->y : 0, x, y,
                up, down, left, right, connected);
  }
  previous_left_axis_x = x;
  previous_left_axis_y = y;
  previous_left_axis_valid = 1;
  previous_cobra_buttons = cobra_buttons;
}
#endif

// Keep the HID-to-lab bit layout in one place. Native set plays and penalties
// publish this same per-port layout into each pad's real Cobra/PadAccessor
// history; touch fallback uses it only when the native lab is not armed.
static uint32_t native_lab_map_hid_buttons(u64 buttons) {
  uint32_t mapped = 0;
  if (buttons & HidNpadButton_B) mapped |= 1u << 0;
  if (buttons & HidNpadButton_A) mapped |= 1u << 1;
  if (buttons & HidNpadButton_Y) mapped |= 1u << 2;
  if (buttons & HidNpadButton_X) mapped |= 1u << 3;
  if (buttons & (HidNpadButton_L | HidNpadButton_AnySL)) mapped |= 1u << 4;
  if (buttons & HidNpadButton_ZL) mapped |= 1u << 5;
  if (buttons & HidNpadButton_StickL) mapped |= 1u << 6;
  if (buttons & (HidNpadButton_R | HidNpadButton_AnySR)) mapped |= 1u << 7;
  if (buttons & HidNpadButton_ZR) mapped |= 1u << 8;
  if (buttons & HidNpadButton_StickR) mapped |= 1u << 9;
  if (buttons & HidNpadButton_Up) mapped |= 1u << 10;
  if (buttons & HidNpadButton_Down) mapped |= 1u << 11;
  if (buttons & HidNpadButton_Left) mapped |= 1u << 12;
  if (buttons & HidNpadButton_Right) mapped |= 1u << 13;
  if (buttons & HidNpadButton_Plus) mapped |= 1u << 14;
  if (buttons & HidNpadButton_Minus) mapped |= 1u << 15;
  return mapped;
}

// Only the dedicated native lab uses Cobra/PadInput for gameplay.
// Normal Exhibition stays on the calibrated multi-touch mapper above.
static void emit_native_lab_pad_input(uint32_t port,
                                      const HidAnalogStickState *left_stick,
                                      const HidAnalogStickState *right_stick,
                                      int connected, u64 buttons) {
  // Mapping contract: HidNpadButton_B => mapped |= 1u << 0;
  // HidNpadButton_A => mapped |= 1u << 1; HidNpadButton_Y => mapped |= 1u << 2;
  // HidNpadButton_X => mapped |= 1u << 3; HidNpadButton_L => mapped |= 1u << 4;
  // HidNpadButton_ZL => mapped |= 1u << 5; HidNpadButton_R => mapped |= 1u << 7;
  // HidNpadButton_ZR => mapped |= 1u << 8; HidNpadButton_AnySL and
  // HidNpadButton_AnySR retain
  // the horizontal Joy-Con shoulder aliases.
  uint32_t mapped = native_lab_map_hid_buttons(buttons);
  int32_t x = connected ? left_stick->x : 0;
  int32_t y = connected ? left_stick->y : 0;
  int32_t right_x = connected ? right_stick->x : 0;
  int32_t right_y = connected ? right_stick->y : 0;
  // Rotate/select the physical Joy-Con stick first (in the poll), then route
  // logical LS to RS only for its set-piece camera modifier. Menus, penalties
  // and ordinary movement retain the normal single-stick mapping.
  pes_controller_native_pad_lab_route_camera_stick(
      port, android_controller_profile(port) != PES_CONTROLLER_PROFILE_FULL,
      connected, &mapped, &x, &y, &right_x, &right_y);
  const int32_t up = y > 0 ? y : 0;
  const int32_t down = y < 0 ? -y : 0;
  const int32_t left = x < 0 ? -x : 0;
  const int32_t right = x > 0 ? x : 0;
  const int32_t right_up = right_y > 0 ? right_y : 0;
  const int32_t right_down = right_y < 0 ? -right_y : 0;
  const int32_t right_left = right_x < 0 ? -right_x : 0;
  const int32_t right_right = right_x > 0 ? right_x : 0;
  pes_controller_native_pad_lab_debug_input(port, mapped, x, y,
                                             right_x, right_y, connected);
  cobra_pad_set_native_input_for_port(
      port, mapped, up, down, left, right,
      right_up, right_down, right_left, right_right, connected);
}

void android_input_poll(void) {
  // libnx aborts inside padUpdate when HID has already been torn down by a
  // game-side exit request. Read the valid shared-memory slots directly and
  // treat unavailable HID as no input so the original shutdown cause survives.
  if (!hidGetSharedmemAddr()) {
    static int warned;
    if (!warned++)
      debugPrintf("input: HID shared memory unavailable; polling disabled\n");
    previous_left_axis_x = 0.0f;
    previous_left_axis_y = 0.0f;
    previous_left_axis_valid = 0;
    previous_hid_buttons = 0;
    previous_hid_buttons_p2 = 0;
    previous_menu_buttons = 0;
    previous_menu_buttons_p2 = 0;
    controller_profiles_initialized = 0;
    physical_touch_tracking = 0;
    replay_touch_requested = 0;
    pes_controller_native_hid_connection_update(0);
    reset_virtual_surfaces();
    FakeTouchState empty = {0};
    reconcile_touch_state(&empty);
    disable_native_pad_bridge();
    return;
  }

  static int touch_initialized;
  if (!touch_initialized) {
    hidInitializeTouchScreen();
    touch_initialized = 1;
    debugPrintf("input: touchscreen polling initialized\n");
  }

  HidNpadCommonState state;
  u64 raw_buttons = 0;
  u64 raw_buttons_p2 = 0;
  HidAnalogStickState left_stick = {0};
  HidAnalogStickState right_stick = {0};
  HidAnalogStickState left_stick_p2 = {0};
  HidAnalogStickState right_stick_p2 = {0};
  int have_left_stick = 0;
  int have_right_stick = 0;
  int have_left_stick_p2 = 0;
  int have_right_stick_p2 = 0;
  int controller_slot_connected = 0;
  int controller_slot_connected_p2 = 0;
  if (hidGetNpadStatesFullKey(HidNpadIdType_No1, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected = 1;
    merge_npad_state(&state, &raw_buttons, &left_stick, &have_left_stick,
                     &right_stick, &have_right_stick);
  }
  if (hidGetNpadStatesJoyDual(HidNpadIdType_No1, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected = 1;
    merge_npad_state(&state, &raw_buttons, &left_stick, &have_left_stick,
                     &right_stick, &have_right_stick);
  }
  if (hidGetNpadStatesJoyLeft(HidNpadIdType_No1, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected = 1;
    merge_npad_state(&state, &raw_buttons, &left_stick, &have_left_stick,
                     &right_stick, &have_right_stick);
  }
  if (hidGetNpadStatesJoyRight(HidNpadIdType_No1, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected = 1;
    merge_npad_state(&state, &raw_buttons, &left_stick, &have_left_stick,
                     &right_stick, &have_right_stick);
  }
  if (hidGetNpadStatesHandheld(HidNpadIdType_Handheld, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected = 1;
    merge_npad_state(&state, &raw_buttons, &left_stick, &have_left_stick,
                     &right_stick, &have_right_stick);
  }
  if (hidGetNpadStatesFullKey(HidNpadIdType_No2, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected_p2 = 1;
    merge_npad_state(&state, &raw_buttons_p2, &left_stick_p2,
                     &have_left_stick_p2, &right_stick_p2,
                     &have_right_stick_p2);
  }
  if (hidGetNpadStatesJoyDual(HidNpadIdType_No2, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected_p2 = 1;
    merge_npad_state(&state, &raw_buttons_p2, &left_stick_p2,
                     &have_left_stick_p2, &right_stick_p2,
                     &have_right_stick_p2);
  }
  if (hidGetNpadStatesJoyLeft(HidNpadIdType_No2, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected_p2 = 1;
    merge_npad_state(&state, &raw_buttons_p2, &left_stick_p2,
                     &have_left_stick_p2, &right_stick_p2,
                     &have_right_stick_p2);
  }
  if (hidGetNpadStatesJoyRight(HidNpadIdType_No2, &state, 1) &&
      (state.attributes & HidNpadAttribute_IsConnected)) {
    controller_slot_connected_p2 = 1;
    merge_npad_state(&state, &raw_buttons_p2, &left_stick_p2,
                     &have_left_stick_p2, &right_stick_p2,
                     &have_right_stick_p2);
  }
  pes_controller_native_hid_connection_update(
      (controller_slot_connected ? 1u : 0u) |
      (controller_slot_connected_p2 ? 2u : 0u));

  float axis_x = 0.0f;
  float axis_y = 0.0f;
  float right_axis_x = 0.0f;
  float right_axis_y = 0.0f;
  float axis_x_p2 = 0.0f;
  float axis_y_p2 = 0.0f;
  float right_axis_x_p2 = 0.0f;
  float right_axis_y_p2 = 0.0f;
  u32 style_p1 = hidGetNpadStyleSet(HidNpadIdType_No1);
  if (!style_p1 && controller_slot_connected)
    style_p1 = hidGetNpadStyleSet(HidNpadIdType_Handheld);
  const u32 style_p2 = hidGetNpadStyleSet(HidNpadIdType_No2);
  const ControllerProfile profile_p1 =
      controller_profile_from_style(style_p1);
  const ControllerProfile profile_p2 =
      controller_profile_from_style(style_p2);
  controller_profile_map_stick(profile_p1, &left_stick, &have_left_stick,
                               &right_stick, &have_right_stick);
  controller_profile_map_stick(profile_p2, &left_stick_p2,
                               &have_left_stick_p2, &right_stick_p2,
                               &have_right_stick_p2);
  normalize_stick(&left_stick, have_left_stick, &axis_x, &axis_y);
  /* Online drag and Exhibition use this one HID -> screen Y conversion. */
  pes_main_menu_pad_axes(axis_x,axis_y);
  normalize_stick(&right_stick, have_right_stick, &right_axis_x,
                  &right_axis_y);
  normalize_stick(&left_stick_p2, have_left_stick_p2, &axis_x_p2,
                  &axis_y_p2);
  normalize_stick(&right_stick_p2, have_right_stick_p2,
                  &right_axis_x_p2, &right_axis_y_p2);
  const u64 buttons = controller_profile_map_buttons(raw_buttons, profile_p1);
  const u64 buttons_p2 =
      controller_profile_map_buttons(raw_buttons_p2, profile_p2);
  const u64 menu_buttons = controller_profile_menu_buttons(
      raw_buttons, profile_p1, &left_stick, have_left_stick);
  const u64 menu_buttons_p2 = controller_profile_menu_buttons(
      raw_buttons_p2, profile_p2, &left_stick_p2, have_left_stick_p2);
  const uint32_t team_selector_buttons[2] = {
      controller_team_selector_buttons(buttons, &left_stick,
                                       have_left_stick),
      controller_team_selector_buttons(buttons_p2, &left_stick_p2,
                                       have_left_stick_p2),
  };
  const int profile_changed =
      controller_profiles_initialized &&
      (profile_p1 != previous_profile_p1 || profile_p2 != previous_profile_p2);
  if (profile_changed) {
    // A grip/orientation change is a logical input-context transition.  Seed
    // both edge detectors with the new samples so a held physical button does
    // not fire a stale action in the new profile.
    previous_hid_buttons = buttons;
    previous_hid_buttons_p2 = buttons_p2;
    previous_menu_buttons = menu_buttons;
    previous_menu_buttons_p2 = menu_buttons_p2;
    previous_team_selector_buttons[0] = team_selector_buttons[0];
    previous_team_selector_buttons[1] = team_selector_buttons[1];
    reset_virtual_surfaces();
    synthetic_input_generation++;
    debugPrintf("input: controller profile changed P1=%s P2=%s styles=0x%x/0x%x\n",
                controller_profile_name(profile_p1),
                controller_profile_name(profile_p2), style_p1, style_p2);
  }
  previous_profile_p1 = profile_p1;
  previous_profile_p2 = profile_p2;
  __atomic_store_n(&controller_profile_published[0], (uint32_t)profile_p1,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&controller_profile_published[1], (uint32_t)profile_p2,
                   __ATOMIC_RELEASE);
  controller_profiles_initialized = 1;
  const int controller_connected = controller_slot_connected;
  const int controller_connected_p2 = controller_slot_connected_p2;
  const uint64_t now_ms = monotonic_ms();
  int control_mode = 0;
  const int gameplay_active = mobile_gameplay_context(&control_mode);
  const int native_pad_lab_active =
      pes_controller_native_pad_lab_active();
  const int set_piece_selector_active =
      pes_controller_set_piece_selector_active();
  static int set_piece_selector_release_pending;
  if (set_piece_selector_active) {
    set_piece_selector_release_pending = 1;
  } else if (set_piece_selector_release_pending) {
    // Do not leak the button that opened/closed the picker into gameplay or
    // ButtonSetplay after the synthetic context changes. Require a complete
    // controller release, including X/Y/ZR and the shoulder buttons.
    if (!buttons && !buttons_p2 && fabsf(axis_x) < 0.55f &&
        fabsf(axis_y) < 0.55f && fabsf(axis_x_p2) < 0.55f &&
        fabsf(axis_y_p2) < 0.55f)
      set_piece_selector_release_pending = 0;
  }
  const int set_piece_selector_isolated =
      set_piece_selector_active || set_piece_selector_release_pending;
  const int inmatch_tutorial_active =
      pes_controller_inmatch_tutorial_active();
  static int inmatch_tutorial_release_pending;
  if (inmatch_tutorial_active) {
    inmatch_tutorial_release_pending = 1;
  } else if (inmatch_tutorial_release_pending && !buttons &&
             fabsf(axis_x) < 0.30f && fabsf(axis_y) < 0.30f &&
             fabsf(right_axis_x) < 0.30f &&
             fabsf(right_axis_y) < 0.30f) {
    inmatch_tutorial_release_pending = 0;
  }
  const int inmatch_tutorial_isolated =
      inmatch_tutorial_active || inmatch_tutorial_release_pending;
  const int pause_camera_active = pes_controller_pause_camera_active();
  const int custom_prematch_gameplan_active =
      pes_controller_custom_prematch_gameplan_active();
  const int custom_postmatch_active =
      pes_controller_custom_postmatch_active();
  const int main_menu_controller_active = pes_main_menu_controller_active();
  const int two_player_team_selector_active =
      pes_controller_2p_team_selector_active();
  const int two_player_prematch_hub_active =
      pes_controller_2p_prematch_hub_active();
  const int two_player_transition_active =
      pes_controller_2p_transition_active();
  const int two_player_custom_frontend_active =
      two_player_team_selector_active || two_player_prematch_hub_active ||
      two_player_transition_active;
  const int menu_controller_active = pes_controller_menu_active();
  if (gameplay_active || main_menu_controller_active)
    pes_controller_result_cursor_clear();
  const int cursor_context = pes_controller_virtual_cursor_context();
  const int cursor_active = cursor_context != PES_VIRTUAL_CURSOR_NONE;
  const int pause_owned_cursor =
      cursor_context == PES_VIRTUAL_CURSOR_PAUSE ||
      (cursor_context == PES_VIRTUAL_CURSOR_GAMEPLAN &&
       pes_controller_gameplan_pause_route());
  const int pause_cursor_p2 =
      pause_owned_cursor && pes_controller_pause_owner_pad() == 1u;
  const float cursor_axis_x = pause_cursor_p2 ? axis_x_p2 : axis_x;
  const float cursor_axis_y = pause_cursor_p2 ? axis_y_p2 : axis_y;
  const int cursor_connected = pause_cursor_p2 ? controller_connected_p2
                                               : controller_connected;
  const u64 cursor_buttons = pause_cursor_p2 ? buttons_p2 : buttons;
  const u64 cursor_previous_buttons = pause_cursor_p2
                                          ? previous_hid_buttons_p2
                                          : previous_hid_buttons;
  const uint32_t penalty_role_p1 = pes_controller_penalty_role_for_pad(0);
  const int penalty_two_player =
      native_pad_lab_active && pes_controller_native_pad_lab_two_player();
  const uint32_t penalty_role_p2 =
      penalty_two_player ? pes_controller_penalty_role_for_pad(1)
                         : PES_PENALTY_NONE;
  const int penalty_active = penalty_role_p1 != PES_PENALTY_NONE ||
                             penalty_role_p2 != PES_PENALTY_NONE;
  PesControllerSnapshot controller_snapshot;
  pes_controller_surface_snapshot(&controller_snapshot);
  if (native_pad_lab_active &&
      controller_snapshot.surface == PES_CONTROLLER_SURFACE_SETPLAY) {
    PesNativePadLabDebug native_debug = {0};
    pes_controller_native_pad_lab_debug_snapshot(&native_debug);
    if (native_debug.context != PES_SETPLAY_NONE)
      native_setplay_owner_pad = native_debug.setplay_pad == 1 ? 1u : 0u;
  }
  const int replay_active =
      controller_snapshot.surface == PES_CONTROLLER_SURFACE_REPLAY;
  const int goal_demo_active =
      controller_snapshot.surface == PES_CONTROLLER_SURFACE_GOAL_DEMO;
  const int generic_cinematic_active =
      controller_snapshot.surface == PES_CONTROLLER_SURFACE_CINEMATIC;
  const uint32_t setplay_context = controller_snapshot.setplay_context;
  pes_controller_native_pad_lab_publish_setplay_context(
      native_pad_lab_active &&
              controller_snapshot.surface == PES_CONTROLLER_SURFACE_SETPLAY
          ? setplay_context
          : PES_SETPLAY_NONE);
  const int cinematic_active = goal_demo_active || replay_active ||
                               generic_cinematic_active;
  int synthetic_context = SYNTHETIC_INPUT_NONE;
  if (set_piece_selector_isolated)
    synthetic_context = SYNTHETIC_INPUT_SET_PIECE_SELECTOR;
  else if (inmatch_tutorial_isolated)
    synthetic_context = SYNTHETIC_INPUT_TUTORIAL;
  else if (replay_active)
    synthetic_context = SYNTHETIC_INPUT_REPLAY;
  else if (goal_demo_active)
    synthetic_context = SYNTHETIC_INPUT_GOAL_DEMO;
  else if (generic_cinematic_active)
    synthetic_context = SYNTHETIC_INPUT_REPLAY;
  else if (penalty_active)
    synthetic_context = SYNTHETIC_INPUT_PENALTY_BASE +
                        (int)penalty_role_p1 + (int)penalty_role_p2 * 4;
  else if (cursor_active)
    synthetic_context = SYNTHETIC_INPUT_CURSOR_BASE + cursor_context;
  else if (controller_snapshot.surface == PES_CONTROLLER_SURFACE_SETPLAY)
    synthetic_context = SYNTHETIC_INPUT_SETPLAY_BASE + setplay_context;
  else if (gameplay_active)
    synthetic_context = SYNTHETIC_INPUT_GAMEPLAY;
  else if (menu_controller_active)
    synthetic_context = SYNTHETIC_INPUT_MENU;
  const int context_changed = synthetic_context_changed(synthetic_context);
  pes_controller_friend_press_update(
      !native_pad_lab_active && controller_connected && !context_changed &&
          synthetic_context == SYNTHETIC_INPUT_GAMEPLAY &&
          control_mode == PES_MOBILE_CONTROL_DEFENSE &&
          (buttons & HidNpadButton_Y) && !(buttons & HidNpadButton_Plus),
      now_ms);
  const int replay_pointer_was_active = replay_touch_requested;
  if (!cinematic_active)
    replay_touch_requested = 0;
  const int gameplan_cursor_active = !set_piece_selector_isolated &&
                                     !inmatch_tutorial_isolated &&
                                     !penalty_active &&
                                     !cinematic_active && cursor_active;

  const int corner_input_allowed=native_pad_lab_active && gameplay_active &&
      !context_changed && !cinematic_active && !penalty_active &&
      !gameplan_cursor_active && !set_piece_selector_isolated &&
      !inmatch_tutorial_isolated && !pause_camera_active &&
      !custom_prematch_gameplan_active && !custom_postmatch_active &&
      !two_player_custom_frontend_active;
  const uint32_t corner_input_p1=corner_tactics_hid(0,now_ms,
      corner_input_allowed,controller_connected,profile_p1,buttons,menu_buttons,
      axis_x,axis_y,right_axis_x,right_axis_y);
  const uint32_t corner_input_p2=corner_tactics_hid(1,now_ms,
      corner_input_allowed && pes_controller_native_pad_lab_two_player(),
      controller_connected_p2,profile_p2,buttons_p2,menu_buttons_p2,
      axis_x_p2,axis_y_p2,right_axis_x_p2,right_axis_y_p2);

  HidTouchScreenState touch_state;
  memset(&touch_state, 0, sizeof(touch_state));
  const int has_touch = hidGetTouchScreenStates(&touch_state, 1) > 0 &&
                        touch_state.count > 0;
  const HidTouchState *touch = has_touch ? &touch_state.touches[0] : NULL;
  const int ended = touch && (touch->attributes & HidTouchAttribute_End);
  const int physical_active = has_touch && !ended;
  const float touch_x =
      touch ? (float)touch->x * (float)screen_width / 1280.0f : 0.0f;
  const float touch_y =
      touch ? (float)touch->y * (float)screen_height / 720.0f : 0.0f;
  const int physical_was_active =
      touch_state_find(&active_touch_state, FAKE_POINTER_PHYSICAL) >= 0;
  const int compact_main_menu_active = main_menu_controller_active;
  if (set_piece_selector_isolated || two_player_custom_frontend_active ||
      ((corner_input_p1|corner_input_p2)&FNX_CORNER_CAPTURE)) {
    physical_touch_tracking = 0;
  } else if (physical_active) {
    physical_touch_last_x = touch_x;
    physical_touch_last_y = touch_y;
    if (!physical_touch_tracking) {
      physical_touch_start_x = touch_x;
      physical_touch_start_y = touch_y;
      physical_touch_tracking = 1;
    }
  } else if (ended) {
    physical_touch_last_x = touch_x;
    physical_touch_last_y = touch_y;
  }

  if (!set_piece_selector_isolated && !two_player_custom_frontend_active &&
      compact_main_menu_active &&
      physical_touch_tracking &&
      !physical_active && screen_width > 0 && screen_height > 0) {
    const float dx = physical_touch_last_x - physical_touch_start_x;
    const float dy = physical_touch_last_y - physical_touch_start_y;
    if (fabsf(dx) <= (float)screen_width * 0.06f &&
        fabsf(dy) <= (float)screen_height * 0.08f) {
      const float normalized_x =
          physical_touch_last_x / (float)screen_width;
      const float normalized_y =
          physical_touch_last_y / (float)screen_height;
      if (pes_controller_menu_physical_tap(normalized_x, normalized_y)) {
        compact_menu_tap_x = physical_touch_last_x;
        compact_menu_tap_y = physical_touch_last_y;
        compact_menu_tap_until_ms = now_ms + 90;
      }
    }
    physical_touch_tracking = 0;
  }

  // An End sample carries the final coordinate. Put it in the UP snapshot even
  // though the desired set no longer contains the physical pointer.
  if (ended) {
    const int active_index =
        touch_state_find(&active_touch_state, FAKE_POINTER_PHYSICAL);
    if (active_index >= 0) {
      active_touch_state.pointers[active_index].x = touch_x;
      active_touch_state.pointers[active_index].y = touch_y;
    }
  }

  FakeTouchState desired = {0};
  if (!set_piece_selector_isolated && !two_player_custom_frontend_active &&
      physical_active &&
      !compact_main_menu_active)
    touch_state_append(&desired, FAKE_POINTER_PHYSICAL, touch_x, touch_y);
  uint32_t replay_pad_buttons = 0;
  if (!context_changed) {
    if (!set_piece_selector_isolated && compact_main_menu_active &&
        compact_menu_tap_until_ms > now_ms)
      touch_state_append(&desired, FAKE_POINTER_MENU, compact_menu_tap_x,
                         compact_menu_tap_y);
    if (set_piece_selector_isolated) {
      reset_virtual_surfaces();
      if (set_piece_selector_active) {
        if (native_pad_lab_active &&
            pes_controller_set_piece_selector_owner_pad() == 1)
          queue_set_piece_selector_input(
              controller_connected_p2, buttons_p2, previous_hid_buttons_p2,
              axis_x_p2, axis_y_p2, now_ms);
        else
          queue_set_piece_selector_input(
              controller_connected, buttons, previous_hid_buttons,
              axis_x, axis_y, now_ms);
      }
    } else if (inmatch_tutorial_isolated) {
      reset_virtual_surfaces();
      if (inmatch_tutorial_active &&
          (buttons & HidNpadButton_A) &&
          !(previous_hid_buttons & HidNpadButton_A))
        pes_controller_inmatch_tutorial_play_request();
    } else if (replay_active) {
      reset_virtual_surfaces();
      const u64 any_buttons = buttons | buttons_p2;
      const u64 any_pressed =
          (buttons & ~previous_hid_buttons) |
          (buttons_p2 & ~previous_hid_buttons_p2);
      replay_pad_buttons =
          append_replay_controller(&desired,
                                   controller_connected ||
                                       controller_connected_p2,
                                   any_buttons,
                                   any_buttons & ~any_pressed, now_ms);
    } else if (goal_demo_active) {
      reset_virtual_surfaces();
      const u64 any_buttons = buttons | buttons_p2;
      const u64 any_pressed =
          (buttons & ~previous_hid_buttons) |
          (buttons_p2 & ~previous_hid_buttons_p2);
      replay_pad_buttons = append_goal_demo_controller(
          controller_connected || controller_connected_p2, any_buttons,
          any_buttons & ~any_pressed,
          controller_snapshot.goal_player,
          controller_snapshot.goal_helper_visible, now_ms);
    } else if (generic_cinematic_active) {
      reset_virtual_surfaces();
      const u64 any_buttons = buttons | buttons_p2;
      const u64 any_pressed =
          (buttons & ~previous_hid_buttons) |
          (buttons_p2 & ~previous_hid_buttons_p2);
      replay_pad_buttons = append_cinematic_skip_controller(
          &desired, controller_connected || controller_connected_p2,
          any_buttons, any_buttons & ~any_pressed, now_ms);
    } else if (penalty_active) {
      reset_virtual_surfaces();
      queue_native_penalty_action(
          &controller_snapshot, 0, controller_connected, buttons,
          previous_hid_buttons, penalty_role_p1, profile_p1);
      if (penalty_two_player)
        queue_native_penalty_action(
            &controller_snapshot, 1, controller_connected_p2, buttons_p2,
            previous_hid_buttons_p2, penalty_role_p2, profile_p2);
      // Native sessions execute dormant console penalty ThinkUnits only after
      // their exact object-table ABI is verified for this pad and role.  A
      // mismatch falls back locally to the mobile gesture; it must not disable
      // the entire native gameplay bridge (the V8.15 ABI ERROR regression).
      if (!pes_controller_native_penalty_ready(0, penalty_role_p1)) {
        append_penalty_controller(&desired, 0, controller_connected, buttons,
                                  previous_hid_buttons,
                                  axis_x, axis_y, right_axis_x, right_axis_y,
                                  penalty_role_p1, now_ms);
      }
      if (penalty_two_player &&
          !pes_controller_native_penalty_ready(1, penalty_role_p2)) {
        append_penalty_controller(&desired, 1, controller_connected_p2,
                                  buttons_p2, previous_hid_buttons_p2,
                                  axis_x_p2, axis_y_p2, right_axis_x_p2,
                                  right_axis_y_p2, penalty_role_p2, now_ms);
      }
    } else {
      if (native_pad_lab_active && gameplay_active) {
        if(!(corner_input_p1&FNX_CORNER_CAPTURE))
        queue_native_lab_setplay_action(
            &controller_snapshot, 0, controller_connected, buttons,
            previous_hid_buttons, profile_p1);
        if(!(corner_input_p2&FNX_CORNER_CAPTURE))
        queue_native_lab_setplay_action(
            &controller_snapshot, 1, controller_connected_p2, buttons_p2,
            previous_hid_buttons_p2, profile_p2);
      } else {
        queue_native_setplay_action(&controller_snapshot, 0, profile_p1,
                                    controller_connected, buttons,
                                    previous_hid_buttons);
        append_virtual_gamepad_touches(
            &desired, axis_x, axis_y, have_left_stick, buttons,
            gameplay_active, control_mode, &controller_snapshot, now_ms);
      }
      if (!custom_prematch_gameplan_active && (gameplan_cursor_active ||
          (cursor_context == PES_VIRTUAL_CURSOR_PAUSE &&
           pes_controller_custom_pause_active()))) {
        if (cursor_context == PES_VIRTUAL_CURSOR_PAUSE &&
            pes_controller_custom_pause_active()) {
          const u64 pause_menu_buttons =
              pause_cursor_p2 ? menu_buttons_p2 : menu_buttons;
          const u64 pause_menu_previous =
              pause_cursor_p2 ? previous_menu_buttons_p2
                              : previous_menu_buttons;
          u64 pressed = pause_menu_buttons & ~pause_menu_previous;
          static int pause_stick_direction;
          static uint64_t pause_stick_repeat_ms;
          const int direction = fabsf(cursor_axis_x) > fabsf(cursor_axis_y)
              ? (cursor_axis_x > 0.55f ? 4 : cursor_axis_x < -0.55f ? 3 : 0)
              : (cursor_axis_y > 0.55f ? 1 : cursor_axis_y < -0.55f ? 2 : 0);
          if (direction && (direction != pause_stick_direction || now_ms >= pause_stick_repeat_ms)) {
            pressed |= direction == 1 ? HidNpadButton_Up : direction == 2 ? HidNpadButton_Down :
                       direction == 3 ? HidNpadButton_Left : HidNpadButton_Right;
            pause_stick_repeat_ms = now_ms + (direction != pause_stick_direction ? 350 : 150);
          }
          pause_stick_direction = direction;
          if (pressed & HidNpadButton_Up)
            pes_controller_custom_pause_input(PES_PAUSE_INPUT_UP);
          else if (pressed & HidNpadButton_Down)
            pes_controller_custom_pause_input(PES_PAUSE_INPUT_DOWN);
          else if (pressed & HidNpadButton_Left)
            pes_controller_custom_pause_input(PES_PAUSE_INPUT_LEFT);
          else if (pressed & HidNpadButton_Right)
            pes_controller_custom_pause_input(PES_PAUSE_INPUT_RIGHT);
          else if (pressed & HidNpadButton_A)
            pes_controller_custom_pause_input(PES_PAUSE_INPUT_DECIDE);
          else if (pressed & HidNpadButton_B)
            pes_controller_custom_pause_input(PES_PAUSE_INPUT_BACK);
        } else {
          append_virtual_cursor_controller(
              &desired, cursor_axis_x, cursor_axis_y, cursor_connected,
              cursor_buttons, cursor_previous_buttons, now_ms, cursor_context,
              pause_cursor_p2 ? profile_p2 : profile_p1);
      }
    }
  }
  // +/- is a frontend pause request, not a gameplay PadCommand. Process the
  // edge independently of synthetic-context transitions so a frame that
  // enters a native set-play surface cannot swallow it.
  int pause_during_play = gameplay_active;
#if PES_MINI_SOCCER_EXPERIMENT
  pause_during_play |= pes_controller_story_spectating() && pes_controller_match_hud_inplay();
#endif
  if (native_pad_lab_active && !penalty_active && !cinematic_active &&
      (pause_during_play || controller_snapshot.surface == PES_CONTROLLER_SURFACE_SETPLAY))
    append_native_pause_touch(
        &desired, controller_connected, buttons, previous_hid_buttons,
        controller_connected_p2, buttons_p2, previous_hid_buttons_p2,
        now_ms);
  if (!set_piece_selector_isolated && !inmatch_tutorial_isolated &&
        !penalty_active && pause_camera_active) {
      const int pause_input_p2 = pes_controller_pause_owner_pad() == 1u;
      const int pause_input_connected =
          pause_input_p2 ? controller_connected_p2 : controller_connected;
      const u64 pause_input_buttons = pause_input_p2 ? buttons_p2 : buttons;
      const u64 pause_input_previous =
          pause_input_p2 ? previous_hid_buttons_p2 : previous_hid_buttons;
      // Settings owns the input; do not also synthesize a native camera swipe.
      static int settings_direction;
      static uint64_t settings_repeat;
      const float sx = pause_input_p2 ? axis_x_p2 : axis_x;
      const float sy = pause_input_p2 ? axis_y_p2 : axis_y;
      const int direction = !pause_input_connected ? 0 :
          sy < -0.55f ? PES_PAUSE_INPUT_UP : sy > 0.55f ? PES_PAUSE_INPUT_DOWN :
          sx < -0.55f ? PES_PAUSE_INPUT_LEFT : sx > 0.55f ? PES_PAUSE_INPUT_RIGHT : 0;
      if (direction && (direction != settings_direction || now_ms >= settings_repeat)) {
        pes_controller_pause_camera_input(direction);
        settings_repeat = now_ms + (direction != settings_direction ? 350 : 150);
      }
      settings_direction = direction;
      const u64 pressed = pause_input_buttons & ~pause_input_previous;
      if (pressed & HidNpadButton_Left)
        pes_controller_pause_camera_input(PES_PAUSE_INPUT_LEFT);
      else if (pressed & HidNpadButton_Right)
        pes_controller_pause_camera_input(PES_PAUSE_INPUT_RIGHT);
      else if (pressed & HidNpadButton_Up)
        pes_controller_pause_camera_input(PES_PAUSE_INPUT_UP);
      else if (pressed & HidNpadButton_Down)
        pes_controller_pause_camera_input(PES_PAUSE_INPUT_DOWN);
      else if (pressed & HidNpadButton_A)
        pes_controller_pause_camera_input(PES_PAUSE_INPUT_DECIDE);
      else if (pressed & HidNpadButton_B)
        pes_controller_pause_camera_input(PES_PAUSE_INPUT_BACK);
    }
    if (!set_piece_selector_isolated && !inmatch_tutorial_isolated &&
        !penalty_active && custom_postmatch_active) {
      const u64 pressed = menu_buttons & ~previous_menu_buttons;
      if (pressed & HidNpadButton_Up)
        pes_controller_custom_postmatch_input(PES_PAUSE_INPUT_UP);
      else if (pressed & HidNpadButton_Down)
        pes_controller_custom_postmatch_input(PES_PAUSE_INPUT_DOWN);
      else if (pressed & HidNpadButton_Left)
        pes_controller_custom_postmatch_input(PES_PAUSE_INPUT_LEFT);
      else if (pressed & HidNpadButton_Right)
        pes_controller_custom_postmatch_input(PES_PAUSE_INPUT_RIGHT);
      else if (pressed & HidNpadButton_A)
        pes_controller_custom_postmatch_input(PES_PAUSE_INPUT_DECIDE);
      else if (pressed & HidNpadButton_B)
        pes_controller_custom_postmatch_input(PES_PAUSE_INPUT_BACK);
    }
    if (!set_piece_selector_isolated && !inmatch_tutorial_isolated &&
        !penalty_active && custom_prematch_gameplan_active) {
      const u64 gameplan_pressed[2] = {
          menu_buttons & ~previous_menu_buttons,
          menu_buttons_p2 & ~previous_menu_buttons_p2,
      };
      const u64 gameplan_buttons[2] = {menu_buttons, menu_buttons_p2};
      const u64 gameplan_previous_buttons[2] = {previous_menu_buttons,
                                                previous_menu_buttons_p2};
      const float gameplan_axis_x[2] = {axis_x, axis_x_p2};
      const float gameplan_axis_y[2] = {axis_y, axis_y_p2};
      for (uint32_t pad = 0; pad < 2; pad++) {
        const u64 pressed = gameplan_pressed[pad];
        const int gameplan_connected =
            pad == 0 ? controller_connected : controller_connected_p2;
        uint32_t current = gameplan_connected
                               ? PES_GAMEPLAN_BUTTON_CONNECTED
                               : 0;
        uint32_t previous = gameplan_connected
                                ? PES_GAMEPLAN_BUTTON_CONNECTED
                                : 0;
        const u64 samples[2] = {gameplan_buttons[pad],
                                gameplan_previous_buttons[pad]};
        for (uint32_t sample = 0; sample < 2; sample++) {
          const u64 value = samples[sample];
          uint32_t *mapped = sample ? &previous : &current;
          if (value & HidNpadButton_Up) *mapped |= PES_GAMEPLAN_BUTTON_UP;
          if (value & HidNpadButton_Down) *mapped |= PES_GAMEPLAN_BUTTON_DOWN;
          if (value & HidNpadButton_Left) *mapped |= PES_GAMEPLAN_BUTTON_LEFT;
          if (value & HidNpadButton_Right) *mapped |= PES_GAMEPLAN_BUTTON_RIGHT;
          if (value & HidNpadButton_A) *mapped |= PES_GAMEPLAN_BUTTON_A;
          if (value & HidNpadButton_B) *mapped |= PES_GAMEPLAN_BUTTON_B;
          if (value & HidNpadButton_Y) *mapped |= PES_GAMEPLAN_BUTTON_Y;
        }
        pes_controller_custom_prematch_gameplan_pad_event(
            pad, current, previous, gameplan_axis_x[pad], gameplan_axis_y[pad]);
        if (pressed & HidNpadButton_B)
          pes_controller_custom_prematch_gameplan_input(
              pad, PES_PAUSE_INPUT_BACK);
        else if (pressed & HidNpadButton_Y)
          pes_controller_custom_prematch_gameplan_input(
              pad, PES_PAUSE_INPUT_ROLE);
        else if (pressed & (HidNpadButton_R | HidNpadButton_AnySR))
          pes_controller_custom_prematch_gameplan_input(
              pad, PES_PAUSE_INPUT_CONDITION);
        else if (pressed & HidNpadButton_A)
          pes_controller_custom_prematch_gameplan_input(
              pad, PES_PAUSE_INPUT_DECIDE);
        else if (pressed & HidNpadButton_Up)
          pes_controller_custom_prematch_gameplan_input(
              pad, PES_PAUSE_INPUT_UP);
        else if (pressed & HidNpadButton_Down)
          pes_controller_custom_prematch_gameplan_input(
              pad, PES_PAUSE_INPUT_DOWN);
        else if (pressed & HidNpadButton_Left)
          pes_controller_custom_prematch_gameplan_input(
              pad, PES_PAUSE_INPUT_LEFT);
        else if (pressed & HidNpadButton_Right)
          pes_controller_custom_prematch_gameplan_input(
              pad, PES_PAUSE_INPUT_RIGHT);
      }
    }
    if (!set_piece_selector_isolated && !inmatch_tutorial_isolated &&
        !penalty_active && !pause_camera_active &&
        !custom_prematch_gameplan_active &&
        !custom_postmatch_active &&
        !cinematic_active && !gameplay_active &&
        !gameplan_cursor_active &&
        menu_controller_active) {
      if (two_player_transition_active) {
        // Consume the release edge as well as the press that initiated the
        // flow change. Nothing may reach the native page under the cover.
        reset_virtual_surfaces();
      } else if (two_player_team_selector_active) {
        // The custom 2P team screen is a two-cursor surface: each local pad
        // owns its own league/team focus and confirm state. Do not synthesize
        // a single P1 touch into the compact menu underneath it.
        reset_virtual_surfaces();
        pes_controller_2p_team_selector_pad_event(
            0, team_selector_buttons[0],
            previous_team_selector_buttons[0]);
        pes_controller_2p_team_selector_pad_event(
            1, team_selector_buttons[1],
            previous_team_selector_buttons[1]);
      } else if (two_player_prematch_hub_active) {
        // The dual selector ends here.  Every shared pre-match option belongs
        // exclusively to P1; P2 stays isolated until live match ownership.
        reset_virtual_surfaces();
        pes_controller_2p_prematch_hub_pad_event(
            0, team_selector_buttons[0],
            previous_team_selector_buttons[0]);
      } else {
        const u64 pressed_p1 = menu_buttons & ~previous_menu_buttons;
        const u64 pressed_p2 = menu_buttons_p2 & ~previous_menu_buttons_p2;
        const u64 start_buttons =
            HidNpadButton_A | HidNpadButton_B | HidNpadButton_X |
            HidNpadButton_Y | HidNpadButton_Up | HidNpadButton_Down |
            HidNpadButton_Left | HidNpadButton_Right |
            HidNpadButton_AnySL | HidNpadButton_AnySR;
        const int a_pressed = pes_controller_start_prompt(NULL, NULL)
                                  ? ((pressed_p1 | pressed_p2) &
                                     start_buttons) != 0
                                  : (pressed_p1 & HidNpadButton_A) != 0;
        const int b_pressed = (menu_buttons & HidNpadButton_B) != 0 &&
                              (previous_menu_buttons & HidNpadButton_B) == 0;
        append_menu_controller_tap(&desired, a_pressed, now_ms);
        append_menu_controller_back(&desired, b_pressed, now_ms);
        append_menu_controller_scroll(&desired, now_ms);
      }
    }
  }
  const int menu_back_was_active =
      touch_state_find(&active_touch_state, FAKE_POINTER_MENU_BACK);
  const int menu_was_active =
      touch_state_find(&active_touch_state, FAKE_POINTER_MENU);
  float menu_x = 0.0f;
  float menu_y = 0.0f;
  if (menu_was_active >= 0) {
    menu_x = active_touch_state.pointers[menu_was_active].x;
    menu_y = active_touch_state.pointers[menu_was_active].y;
  }
  reconcile_touch_state(&desired);
  if (menu_was_active >= 0 &&
      !context_changed &&
      !set_piece_selector_isolated &&
      !two_player_custom_frontend_active &&
      !cinematic_active && !replay_pointer_was_active &&
      touch_state_find(&active_touch_state, FAKE_POINTER_MENU) < 0 &&
      screen_width > 0 && screen_height > 0)
    pes_controller_menu_tap(menu_x / (float)screen_width,
                            menu_y / (float)screen_height);
  if (menu_back_was_active >= 0 &&
      !context_changed &&
      !set_piece_selector_isolated &&
      !two_player_custom_frontend_active &&
      !cinematic_active && !replay_pointer_was_active &&
      touch_state_find(&active_touch_state, FAKE_POINTER_MENU_BACK) < 0)
    pes_controller_menu_back_pressed();

  const int physical_is_active =
      touch_state_find(&active_touch_state, FAKE_POINTER_PHYSICAL) >= 0;
  if (!set_piece_selector_isolated && !two_player_custom_frontend_active &&
      !compact_main_menu_active &&
      physical_was_active &&
      !physical_is_active &&
      physical_touch_tracking && screen_width > 0 && screen_height > 0) {
    const float dx = physical_touch_last_x - physical_touch_start_x;
    const float dy = physical_touch_last_y - physical_touch_start_y;
    // Only a short click may activate the Matchmaking cards; normal swipes
    // continue exclusively through Android's original touch stream.
    if (!cinematic_active && !replay_pointer_was_active &&
        fabsf(dx) <= (float)screen_width * 0.06f &&
        fabsf(dy) <= (float)screen_height * 0.08f) {
      const int menu_consumed = pes_controller_menu_physical_tap(
          physical_touch_last_x / (float)screen_width,
          physical_touch_last_y / (float)screen_height);
      if (!menu_consumed)
        pes_exhibition_matchmaking_tap(
            physical_touch_last_x / (float)screen_width,
            physical_touch_last_y / (float)screen_height);
    } else if (!cinematic_active && !replay_pointer_was_active &&
               !gameplay_active && menu_controller_active) {
      // Let the team picker move its custom focus to the visible edge after
      // a native list swipe. The Android stream still performs the scrolling.
      pes_controller_menu_physical_swipe(
          physical_touch_start_x / (float)screen_width,
          physical_touch_start_y / (float)screen_height,
          physical_touch_last_x / (float)screen_width,
          physical_touch_last_y / (float)screen_height);
    }
    physical_touch_tracking = 0;
  }
  if (!physical_was_active && physical_is_active && touch)
    debugPrintf("input: touch down raw=%u,%u android=%.1f,%.1f\n",
                touch->x, touch->y, touch_x, touch_y);
  else if (physical_was_active && !physical_is_active)
    debugPrintf("input: touch up android=%.1f,%.1f\n", touch_x, touch_y);

#ifdef DEBUG_LOG
  log_controller_input(&left_stick, have_left_stick, buttons, axis_x, axis_y,
                       gameplay_active, control_mode);
#endif
  if (context_changed)
    disable_native_pad_bridge();
  else if (set_piece_selector_isolated || inmatch_tutorial_isolated)
    disable_native_pad_bridge();
  else if (penalty_active && native_pad_lab_active) {
    emit_native_lab_pad_input(0, &left_stick, &right_stick,
                              controller_connected, buttons);
    emit_native_lab_pad_input(1, &left_stick_p2, &right_stick_p2,
                              controller_connected_p2, buttons_p2);
  }
  else if (penalty_active)
    disable_native_pad_bridge();
  else if (cinematic_active)
    emit_replay_pad_input(controller_connected || controller_connected_p2,
                          replay_pad_buttons);
  else if (custom_prematch_gameplan_active)
    // The live Pause child still publishes a native cursor heartbeat while
    // our editor owns raw HID. Do not send a second stream to the hidden child.
    disable_native_pad_bridge();
  else if (gameplan_cursor_active)
    emit_virtual_cursor_pad_input(cursor_connected, cursor_buttons,
                                  cursor_context,
                                  pause_cursor_p2 ? profile_p2 : profile_p1);
  else if (pause_camera_active)
    disable_native_pad_bridge();
  else if (custom_postmatch_active)
    disable_native_pad_bridge();
  else if (two_player_custom_frontend_active)
    // Team selection and the pre-match hub consume their own frontend input.
    // Do this before the native lab/gameplay branch so P2 can never leak a
    // pad event into the bootstrap while P1 is navigating the hub.
    disable_native_pad_bridge();
  else if (native_pad_lab_active && gameplay_active)
  {
    u64 native_buttons = buttons;
    u64 native_buttons_p2 = buttons_p2;
    if((corner_input_p1&FNX_CORNER_AVAILABLE) && profile_p1==PES_CONTROLLER_PROFILE_FULL)
      native_buttons&=~HidNpadButton_Left;
    if((corner_input_p2&FNX_CORNER_AVAILABLE) && profile_p2==PES_CONTROLLER_PROFILE_FULL)
      native_buttons_p2&=~HidNpadButton_Left;
    // Pause is dispatched as a stock frontend event, not through a gameplay
    // ThinkUnit. Keep +/- out of Cobra history to prevent duplicate handling.
    native_buttons &= ~(HidNpadButton_Plus | HidNpadButton_Minus);
    native_buttons_p2 &= ~(HidNpadButton_Plus | HidNpadButton_Minus);
    if (controller_snapshot.surface == PES_CONTROLLER_SURFACE_SETPLAY) {
      // Full controllers retain D-pad Right for the stock selector.  Single
      // Joy-Cons use the L1+R1 chord; consume the chord after dispatch so it
      // cannot also toggle position shift/trajectory in the native bridge.
      const u64 reserved_full = HidNpadButton_Right | HidNpadButton_Minus;
      native_buttons &= ~reserved_full;
      native_buttons_p2 &= ~reserved_full;
      if (single_joy_setplay_chord_held(profile_p1, buttons))
        native_buttons &= ~(HidNpadButton_L | HidNpadButton_R |
                            HidNpadButton_AnySL | HidNpadButton_AnySR);
      if (single_joy_setplay_chord_held(profile_p2, buttons_p2))
        native_buttons_p2 &= ~(HidNpadButton_L | HidNpadButton_R |
                               HidNpadButton_AnySL | HidNpadButton_AnySR);
    }
    HidAnalogStickState corner_neutral_stick={0};
    const int corner_capture_p1=(corner_input_p1&FNX_CORNER_CAPTURE)!=0;
    const int corner_capture_p2=(corner_input_p2&FNX_CORNER_CAPTURE)!=0;
    emit_native_lab_pad_input(0,corner_capture_p1 ? &corner_neutral_stick : &left_stick,
        corner_capture_p1 ? &corner_neutral_stick : &right_stick,
        controller_connected,corner_capture_p1 ? 0 : native_buttons);
    emit_native_lab_pad_input(1,corner_capture_p2 ? &corner_neutral_stick : &left_stick_p2,
        corner_capture_p2 ? &corner_neutral_stick : &right_stick_p2,
        controller_connected_p2,corner_capture_p2 ? 0 : native_buttons_p2);
  }
  else if (!gameplay_active && menu_controller_active)
    emit_menu_pad_input(&left_stick, have_left_stick, menu_buttons,
                        have_left_stick);
  else
    disable_native_pad_bridge();
  previous_hid_buttons =
      context_changed ? 0 : (controller_connected ? buttons : 0);
  previous_hid_buttons_p2 =
      context_changed ? 0 : (controller_connected_p2 ? buttons_p2 : 0);
  previous_menu_buttons =
      context_changed ? 0 : (controller_connected ? menu_buttons : 0);
  previous_menu_buttons_p2 =
      context_changed ? 0 : (controller_connected_p2 ? menu_buttons_p2 : 0);
  previous_team_selector_buttons[0] =
      context_changed || !two_player_custom_frontend_active ||
              !controller_connected
          ? 0
          : team_selector_buttons[0];
  previous_team_selector_buttons[1] =
      context_changed || !two_player_custom_frontend_active ||
              !controller_connected_p2
          ? 0
          : team_selector_buttons[1];
}

void *ALooper_prepare_fake(int opts) {
  (void)opts;
  return &tls_looper;
}

int ALooper_addFd_fake(void *looper_ptr, int fd, int ident, int events,
                       int (*callback)(int, int, void *), void *data) {
  FakeLooper *looper = looper_ptr ? looper_ptr : &tls_looper;
  for (int i = 0; i < looper->count; i++) {
    if (looper->fds[i].fd == fd) {
      looper->fds[i] = (FakeLooperFd){fd, ident, events, callback, data};
      return 1;
    }
  }
  if (looper->count >= (int)(sizeof(looper->fds) / sizeof(looper->fds[0])))
    return -1;
  looper->fds[looper->count++] =
      (FakeLooperFd){fd, ident, events, callback, data};
  return 1;
}

int ALooper_pollAll_fake(int timeout_ms, int *out_fd, int *out_events,
                         void **out_data) {
#ifdef PERF_TRACE
  const uint64_t perf_begin = perf_trace_now_ns();
  void *const perf_caller = __builtin_return_address(0);
#define ALOOPER_RETURN(value)                                                  \
  do {                                                                         \
    const int perf_result = (value);                                            \
    perf_trace_record(PERF_TRACE_LOOPER, perf_caller,                           \
                      timeout_ms > 0 ? (uint64_t)timeout_ms * 1000000ULL : 0,   \
                      perf_trace_now_ns() - perf_begin, perf_result < -3);      \
    return perf_result;                                                         \
  } while (0)
#else
#define ALOOPER_RETURN(value) return (value)
#endif
  FakeLooper *looper = &tls_looper;
  if (looper->count == 0) {
    if (timeout_ms > 0)
      svcSleepThread((int64_t)timeout_ms * 1000000LL);
    ALOOPER_RETURN(ALOOPER_POLL_TIMEOUT);
  }

  struct pollfd poll_fds[8];
  for (int i = 0; i < looper->count; i++) {
    poll_fds[i].fd = looper->fds[i].fd;
    poll_fds[i].events = POLLIN;
    poll_fds[i].revents = 0;
  }
  const int rc = poll_dispatch_fake(poll_fds, looper->count, timeout_ms);
  if (rc == 0)
    ALOOPER_RETURN(ALOOPER_POLL_TIMEOUT);
  if (rc < 0)
    ALOOPER_RETURN(errno == EINTR ? ALOOPER_POLL_WAKE : ALOOPER_POLL_ERROR);

  for (int i = 0; i < looper->count; i++) {
    if (!poll_fds[i].revents)
      continue;
    FakeLooperFd *entry = &looper->fds[i];
    if (out_fd)
      *out_fd = entry->fd;
    if (out_events)
      *out_events = entry->events;
    if (out_data)
      *out_data = entry->data;
    if (entry->callback) {
      entry->callback(entry->fd, entry->events, entry->data);
      ALOOPER_RETURN(ALOOPER_POLL_CALLBACK);
    }
    ALOOPER_RETURN(entry->ident);
  }
  ALOOPER_RETURN(ALOOPER_POLL_WAKE);
#undef ALOOPER_RETURN
}

int AInputQueue_attachLooper_fake(void *queue_ptr, void *looper_ptr, int ident,
                                  int (*callback)(int, int, void *), void *data) {
  FakeInputQueue *queue = queue_ptr;
  queue->looper = looper_ptr;
  return ALooper_addFd_fake(looper_ptr, queue->pipe_fd[0], ident,
                            ALOOPER_EVENT_INPUT, callback, data);
}

void AInputQueue_detachLooper_fake(void *queue_ptr) {
  FakeInputQueue *queue = queue_ptr;
  if (!queue || !queue->looper)
    return;
  FakeLooper *looper = queue->looper;
  for (int i = 0; i < looper->count; i++) {
    if (looper->fds[i].fd == queue->pipe_fd[0]) {
      memmove(&looper->fds[i], &looper->fds[i + 1],
              (looper->count - i - 1) * sizeof(looper->fds[0]));
      looper->count--;
      break;
    }
  }
  queue->looper = NULL;
}

int AInputQueue_getEvent_fake(void *queue_ptr, void **out_event) {
  FakeInputQueue *queue = queue_ptr;
  uint8_t wake;
  (void)read_dispatch_fake(queue->pipe_fd[0], &wake, sizeof(wake));
  pthread_mutex_lock(&queue->mutex);
  if (queue->head == queue->tail) {
    pthread_mutex_unlock(&queue->mutex);
    return -1;
  }
  *out_event = queue->events[queue->head];
  queue->head = (queue->head + 1) % 64;
  pthread_mutex_unlock(&queue->mutex);
  return 0;
}

int AInputQueue_preDispatchEvent_fake(void *queue, void *event) {
  (void)queue;
  (void)event;
  return 0;
}

void AInputQueue_finishEvent_fake(void *queue, void *event, int handled) {
  (void)queue;
  (void)handled;
  free(event);
}

int AInputEvent_getType_fake(void *event) { return ((FakeInputEvent *)event)->type; }
int AInputEvent_getDeviceId_fake(void *event) { return ((FakeInputEvent *)event)->device_id; }
int AInputEvent_getSource_fake(void *event) { return ((FakeInputEvent *)event)->source; }
int AKeyEvent_getAction_fake(void *event) { return ((FakeInputEvent *)event)->action; }
int AKeyEvent_getFlags_fake(void *event) { return ((FakeInputEvent *)event)->flags; }
int AKeyEvent_getKeyCode_fake(void *event) { return ((FakeInputEvent *)event)->keycode; }
int AKeyEvent_getMetaState_fake(void *event) { return ((FakeInputEvent *)event)->meta_state; }
int AMotionEvent_getAction_fake(void *event) { return ((FakeInputEvent *)event)->action; }
int AMotionEvent_getButtonState_fake(void *event) { return ((FakeInputEvent *)event)->button_state; }
size_t AMotionEvent_getPointerCount_fake(void *event) {
  return ((FakeInputEvent *)event)->pointer_count;
}
int AMotionEvent_getPointerId_fake(void *event, size_t pointer_index) {
  FakeInputEvent *input = event;
  if (pointer_index >= input->pointer_count)
    return -1;
  return input->pointers[pointer_index].pointer_id;
}
float AMotionEvent_getX_fake(void *event, size_t pointer_index) {
  FakeInputEvent *input = event;
  if (pointer_index >= input->pointer_count)
    return 0.0f;
  return input->pointers[pointer_index].x;
}
float AMotionEvent_getY_fake(void *event, size_t pointer_index) {
  FakeInputEvent *input = event;
  if (pointer_index >= input->pointer_count)
    return 0.0f;
  return input->pointers[pointer_index].y;
}

typedef struct {
  char **names;
  int count;
  int index;
} FakeAssetDir;

void *AAssetManager_openDir_fake(void *mgr, const char *path) {
  (void)mgr;
  FakeAssetDir *result = calloc(1, sizeof(*result));
  if (!result)
    return NULL;

  char candidate[0x400];
  DIR *dir = NULL;
  if (path && path[0])
    dir = opendir(path);
  else
    dir = opendir("assets");
  if (!dir) {
    snprintf(candidate, sizeof(candidate), "assets/%s", path ? path : "");
    dir = opendir(candidate);
  }
  if (!dir)
    return result;

  struct dirent *entry;
  while ((entry = readdir(dir))) {
    if (entry->d_name[0] == '.' &&
        (entry->d_name[1] == '\0' ||
         (entry->d_name[1] == '.' && entry->d_name[2] == '\0')))
      continue;
    char **names = realloc(result->names,
                           (size_t)(result->count + 1) * sizeof(*names));
    if (!names)
      break;
    result->names = names;
    result->names[result->count] = strdup(entry->d_name);
    if (!result->names[result->count])
      break;
    result->count++;
  }
  closedir(dir);
  return result;
}

const char *AAssetDir_getNextFileName_fake(void *dir_ptr) {
  FakeAssetDir *dir = dir_ptr;
  if (!dir || dir->index >= dir->count)
    return NULL;
  return dir->names[dir->index++];
}

void AAssetDir_close_fake(void *dir_ptr) {
  FakeAssetDir *dir = dir_ptr;
  if (!dir)
    return;
  for (int i = 0; i < dir->count; i++)
    free(dir->names[i]);
  free(dir->names);
  free(dir);
}

void *AConfiguration_new_fake(void) { return calloc(1, 16); }
void AConfiguration_delete_fake(void *config) { free(config); }
void AConfiguration_fromAssetManager_fake(void *config, void *mgr) {
  (void)config;
  (void)mgr;
}
void AConfiguration_getLanguage_fake(void *config, char out[2]) {
  (void)config;
  out[0] = 'e';
  out[1] = 'n';
}
void AConfiguration_getCountry_fake(void *config, char out[2]) {
  (void)config;
  out[0] = 'U';
  out[1] = 'S';
}

void ANativeActivity_setWindowFormat_fake(void *activity_ptr, int format) {
  (void)activity_ptr;
  (void)format;
}
void ANativeWindow_acquire_fake(void *window) { (void)window; }

int mprotect_fake(void *addr, size_t length, int prot) {
  debugPrintf("mprotect(%p, %zu, %x)\n", addr, length, prot);
  return 0;
}
int madvise_fake(void *addr, size_t length, int advice) {
  debugPrintf("madvise(%p, %zu, %x)\n", addr, length, advice);
  return 0;
}
int mlock_fake(const void *addr, size_t length) {
  debugPrintf("mlock(%p, %zu)\n", addr, length);
  return 0;
}

int clock_nanosleep_fake(int clock_id, int flags, const void *request_ptr,
                         void *remain_ptr) {
  const uint64_t perf_begin = perf_trace_now_ns();
  void *const perf_caller = __builtin_return_address(0);
  const struct timespec *request = request_ptr;
  struct timespec delay = *request;
  if (flags & TIMER_ABSTIME) {
    struct timespec now;
    if (clock_gettime(clock_id, &now) < 0) {
      const int result = errno;
      perf_trace_record(PERF_TRACE_CLOCK_NANOSLEEP, perf_caller, 0,
                        perf_trace_now_ns() - perf_begin, result);
      return result;
    }
    delay.tv_sec -= now.tv_sec;
    delay.tv_nsec -= now.tv_nsec;
    if (delay.tv_nsec < 0) {
      delay.tv_sec--;
      delay.tv_nsec += 1000000000L;
    }
    if (delay.tv_sec < 0) {
      perf_trace_record(PERF_TRACE_CLOCK_NANOSLEEP, perf_caller, 0,
                        perf_trace_now_ns() - perf_begin, 0);
      return 0;
    }
  }
  uint64_t requested_ns = 0;
  if (delay.tv_sec >= 0 && delay.tv_nsec >= 0)
    requested_ns = (uint64_t)delay.tv_sec * 1000000000ULL +
                   (uint64_t)delay.tv_nsec;
  const int result = nanosleep(&delay, remain_ptr) < 0 ? errno : 0;
  perf_trace_record(PERF_TRACE_CLOCK_NANOSLEEP, perf_caller, requested_ns,
                    perf_trace_now_ns() - perf_begin, result);
  return result;
}

int fdatasync_fake(int fd) { return fsync(fd); }

int64_t lseek64_fake(int fd, int64_t offset, int whence) {
  return (int64_t)lseek(fd, (off_t)offset, whence);
}

ssize_t pread64_fake(int fd, void *buf, size_t count, int64_t offset) {
  static pthread_mutex_t io_mutex = PTHREAD_MUTEX_INITIALIZER;
  pthread_mutex_lock(&io_mutex);
  const off_t position = lseek(fd, 0, SEEK_CUR);
  ssize_t result = -1;
  if (position >= 0 && lseek(fd, (off_t)offset, SEEK_SET) >= 0) {
    result = read_dispatch_fake(fd, buf, count);
    (void)lseek(fd, position, SEEK_SET);
  }
  pthread_mutex_unlock(&io_mutex);
  return result;
}

ssize_t pwrite64_fake(int fd, const void *buf, size_t count, int64_t offset) {
  static pthread_mutex_t io_mutex = PTHREAD_MUTEX_INITIALIZER;
  pthread_mutex_lock(&io_mutex);
  const off_t position = lseek(fd, 0, SEEK_CUR);
  ssize_t result = -1;
  if (position >= 0 && lseek(fd, (off_t)offset, SEEK_SET) >= 0) {
    result = write_dispatch_fake(fd, buf, count);
    (void)lseek(fd, position, SEEK_SET);
  }
  pthread_mutex_unlock(&io_mutex);
  return result;
}

extern so_module avs_mod;
extern so_module afp_mod;
extern so_module ue4_mod;

static _Thread_local char dl_error[128];

static void dl_set_error(const char *message) {
  strlcpy(dl_error, message, sizeof(dl_error));
}

void *dlopen_fake(const char *filename, int flags) {
  (void)flags;
  dl_error[0] = '\0';
  if (!filename)
    return (void *)-1;
  if (strstr(filename, "libUE4.so"))
    return &ue4_mod;
  if (strstr(filename, "libavs2-core.so"))
    return &avs_mod;
  if (strstr(filename, "libafp-core.so"))
    return &afp_mod;
  if (strstr(filename, "libaaudio.so")) {
    debugPrintf("dlopen: exposing AAudio shim for %s\n", filename);
    return (void *)-1;
  }
  if (strstr(filename, "libc.so") || strstr(filename, "libm.so") ||
      strstr(filename, "libdl.so") || strstr(filename, "libandroid.so") ||
      strstr(filename, "libEGL.so") || strstr(filename, "libGLESv2.so") ||
      strstr(filename, "libOpenSLES.so") || strstr(filename, "libz.so"))
    return (void *)-1;
  dl_set_error("library is not part of the PES21 NX runtime");
  return NULL;
}

static uintptr_t lookup_module_symbol(so_module *module, const char *symbol) {
  if (!module || !module->load_virtbase)
    return 0;
  return so_try_find_addr_rx(module, symbol);
}

void *dlsym_fake(void *handle, const char *symbol) {
  dl_error[0] = '\0';
  if (!symbol) {
    dl_set_error("invalid symbol name");
    return NULL;
  }

  DynLibFunction *import =
      so_find_import(dynlib_functions, dynlib_numfunctions, symbol);
  if (import) {
    if (strncmp(symbol, "AAudio", 6) == 0)
      debugPrintf("dlsym: %s -> %p\n", symbol, (void *)import->func);
    return (void *)import->func;
  }

  uintptr_t address = 0;
  if (handle == &ue4_mod)
    address = lookup_module_symbol(&ue4_mod, symbol);
  else if (handle == &avs_mod)
    address = lookup_module_symbol(&avs_mod, symbol);
  else if (handle == &afp_mod)
    address = lookup_module_symbol(&afp_mod, symbol);
  else {
    address = lookup_module_symbol(&ue4_mod, symbol);
    if (!address)
      address = lookup_module_symbol(&afp_mod, symbol);
    if (!address)
      address = lookup_module_symbol(&avs_mod, symbol);
  }
  if (!address)
    dl_set_error("symbol was not found");
  return (void *)address;
}

int dlclose_fake(void *handle) {
  (void)handle;
  return 0;
}

char *dlerror_fake(void) {
  if (!dl_error[0])
    return NULL;
  return dl_error;
}

typedef struct {
  const char *file_name;
  void *file_base;
  const char *symbol_name;
  void *symbol_address;
} FakeDlInfo;

int dladdr_fake(const void *address_ptr, void *info_ptr) {
  const uintptr_t address = (uintptr_t)address_ptr;
  FakeDlInfo *info = info_ptr;
  so_module *modules[] = {&ue4_mod, &afp_mod, &avs_mod};
  for (unsigned int i = 0; i < sizeof(modules) / sizeof(modules[0]); i++) {
    so_module *module = modules[i];
    const uintptr_t base = (uintptr_t)module->load_virtbase;
    if (base && address >= base && address < base + module->load_size) {
      if (info) {
        info->file_name = module->name;
        info->file_base = module->load_virtbase;
        info->symbol_name = NULL;
        info->symbol_address = NULL;
      }
      return 1;
    }
  }
  return 0;
}

#define FAKE_EPOLL_BASE 0x71000000
#define FAKE_EPOLL_COUNT 8
#define FAKE_EPOLL_FDS 64

typedef struct __attribute__((packed)) {
  uint32_t events;
  uint64_t data;
} FakeEpollEvent;

typedef struct {
  int used;
  int count;
  struct {
    int fd;
    FakeEpollEvent event;
  } entries[FAKE_EPOLL_FDS];
} FakeEpoll;

static FakeEpoll fake_epolls[FAKE_EPOLL_COUNT];

static int close_epoll_fd(int fd) {
  const int index = fd - FAKE_EPOLL_BASE;
  if (index < 0 || index >= FAKE_EPOLL_COUNT || !fake_epolls[index].used)
    return 0;
  memset(&fake_epolls[index], 0, sizeof(fake_epolls[index]));
  return 1;
}

static FakeEpoll *get_epoll(int epfd) {
  const int index = epfd - FAKE_EPOLL_BASE;
  if (index < 0 || index >= FAKE_EPOLL_COUNT || !fake_epolls[index].used)
    return NULL;
  return &fake_epolls[index];
}

int epoll_create_fake(int size) {
  (void)size;
  for (int i = 0; i < FAKE_EPOLL_COUNT; i++) {
    if (!fake_epolls[i].used) {
      memset(&fake_epolls[i], 0, sizeof(fake_epolls[i]));
      fake_epolls[i].used = 1;
      return FAKE_EPOLL_BASE + i;
    }
  }
  errno = EMFILE;
  return -1;
}

int epoll_ctl_fake(int epfd, int operation, int fd, void *event_ptr) {
  FakeEpoll *epoll = get_epoll(epfd);
  FakeEpollEvent *event = event_ptr;
  if (!epoll) {
    errno = EBADF;
    return -1;
  }
  int index = -1;
  for (int i = 0; i < epoll->count; i++)
    if (epoll->entries[i].fd == fd) {
      index = i;
      break;
    }
  if (operation == 1) {
    if (index >= 0 || !event || epoll->count >= FAKE_EPOLL_FDS) {
      errno = index >= 0 ? EEXIST : ENOSPC;
      return -1;
    }
    epoll->entries[epoll->count].fd = fd;
    epoll->entries[epoll->count].event = *event;
    epoll->count++;
    return 0;
  }
  if (operation == 2) {
    if (index < 0) {
      errno = ENOENT;
      return -1;
    }
    memmove(&epoll->entries[index], &epoll->entries[index + 1],
            (size_t)(epoll->count - index - 1) * sizeof(epoll->entries[0]));
    epoll->count--;
    return 0;
  }
  if (operation == 3 && index >= 0 && event) {
    epoll->entries[index].event = *event;
    return 0;
  }
  errno = EINVAL;
  return -1;
}

int epoll_wait_fake(int epfd, void *events_ptr, int max_events,
                    int timeout_ms) {
  FakeEpoll *epoll = get_epoll(epfd);
  FakeEpollEvent *events = events_ptr;
  if (!epoll || !events || max_events <= 0) {
    errno = EINVAL;
    return -1;
  }
  struct pollfd poll_fds[FAKE_EPOLL_FDS];
  for (int i = 0; i < epoll->count; i++) {
    poll_fds[i].fd = epoll->entries[i].fd;
    poll_fds[i].events = (short)epoll->entries[i].event.events;
    poll_fds[i].revents = 0;
  }
  const int ready = poll_dispatch_fake(poll_fds, epoll->count, timeout_ms);
  if (ready <= 0)
    return ready;
  int output_count = 0;
  for (int i = 0; i < epoll->count && output_count < max_events; i++) {
    if (!poll_fds[i].revents)
      continue;
    events[output_count] = epoll->entries[i].event;
    events[output_count].events = (uint32_t)poll_fds[i].revents;
    output_count++;
  }
  return output_count;
}

typedef struct {
  uint64_t type;
  uint64_t block_size;
  uint64_t blocks;
  uint64_t blocks_free;
  uint64_t blocks_available;
  uint64_t files;
  uint64_t files_free;
  uint32_t fsid[2];
  uint64_t name_length;
  uint64_t fragment_size;
  uint64_t flags;
  uint64_t spare[4];
} BionicStatFs;

int statfs_fake(const char *path, void *buf_ptr) {
  struct statvfs source;
  BionicStatFs *buf = buf_ptr;
  if (!buf || statvfs(path, &source) < 0)
    return -1;
  memset(buf, 0, sizeof(*buf));
  buf->block_size = source.f_bsize;
  buf->blocks = source.f_blocks;
  buf->blocks_free = source.f_bfree;
  buf->blocks_available = source.f_bavail;
  buf->files = source.f_files;
  buf->files_free = source.f_ffree;
  buf->name_length = source.f_namemax;
  buf->fragment_size = source.f_frsize;
  buf->flags = source.f_flag;
  return 0;
}

typedef struct {
  int64_t uptime;
  uint64_t loads[3];
  uint64_t total_ram;
  uint64_t free_ram;
  uint64_t shared_ram;
  uint64_t buffer_ram;
  uint64_t total_swap;
  uint64_t free_swap;
  uint16_t processes;
  uint16_t padding;
  uint64_t total_high;
  uint64_t free_high;
  uint32_t memory_unit;
} BionicSysinfo;

int sysinfo_fake(void *info_ptr) {
  BionicSysinfo *info = info_ptr;
  if (!info) {
    errno = EFAULT;
    return -1;
  }
  memset(info, 0, sizeof(*info));
  uint64_t total = 0;
  uint64_t used = 0;
  svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
  svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
  info->total_ram = total;
  info->free_ram = total > used ? total - used : 0;
  info->processes = 1;
  info->memory_unit = 1;
  return 0;
}

int isfinitef_fake(float value) { return isfinite(value); }

int getpriority_fake(int which, int who) {
  (void)which;
  (void)who;
  return 0;
}

int setpriority_fake(int which, int who, int priority) {
  (void)which;
  (void)who;
  (void)priority;
  return 0;
}

typedef struct {
  uint64_t current;
  uint64_t maximum;
} BionicRLimit;

int getrlimit_fake(int resource, void *limit_ptr) {
  (void)resource;
  BionicRLimit *limit = limit_ptr;
  if (!limit) {
    errno = EFAULT;
    return -1;
  }
  limit->current = UINT64_MAX;
  limit->maximum = UINT64_MAX;
  return 0;
}

int setrlimit_fake(int resource, const void *limit) {
  (void)resource;
  (void)limit;
  return 0;
}

char *if_indextoname_fake(unsigned int index, char *name) {
  if (!name || index == 0) {
    errno = ENXIO;
    return NULL;
  }
  strlcpy(name, index == 1 ? "lo" : "wlan0", 16);
  return name;
}

int pthread_getschedparam_fake(uintptr_t thread, int *policy, void *param_ptr) {
  (void)thread;
  struct sched_param *param = param_ptr;
  if (policy)
    *policy = SCHED_OTHER;
  if (param)
    param->sched_priority = 0;
  return 0;
}

unsigned int getuid_fake(void) { return 0; }
unsigned int getgid_fake(void) { return 0; }

int pause_fake(void) {
  svcSleepThread(1000000LL);
  errno = EINTR;
  return -1;
}

int sigaction_fake(int signal_number, const void *action, void *old_action) {
  (void)signal_number;
  (void)action;
  if (old_action)
    memset(old_action, 0, 32);
  return 0;
}

int sigemptyset_fake(void *set) {
  if (!set) {
    errno = EINVAL;
    return -1;
  }
  memset(set, 0, 16);
  return 0;
}

long timezone_fake = 0;
char *tzname_fake[2] = {"UTC", "UTC"};

int pthread_rwlock_init_fake(void **rw, const void *attr) {
  (void)attr;
  *rw = NULL;
  return 0;
}
int pthread_rwlock_destroy_fake(void **rw) {
  if (rw && *rw) {
    free(*rw);
    *rw = NULL;
  }
  return 0;
}
int pthread_rwlock_tryrdlock_fake(void **rw) {
  return pthread_rwlock_rdlock_fake(rw);
}
int pthread_rwlock_trywrlock_fake(void **rw) {
  return pthread_rwlock_wrlock_fake(rw);
}

static uintptr_t require_export(so_module *mod, const char *name) {
  const uintptr_t addr = so_try_find_addr_rx(mod, name);
  if (!addr)
    fatal_error("Missing UE4 export:\n%s", name);
  debugPrintf("bootstrap: export %s = %p\n", name, (void *)addr);
  return addr;
}

void android_runtime_bootstrap(so_module *ue4) {
  void (*native_activity_on_create)(ANativeActivity *, void *, size_t) =
      (void *)require_export(ue4, "ANativeActivity_onCreate");
  void (*set_global)(void *, void *, int, void *, void *, int, void *) =
      (void *)require_export(
          ue4, "Java_com_epicgames_ue4_GameActivity_nativeSetGlobalActivity");
  void (*set_window)(void *, void *, int, int) = (void *)require_export(
      ue4, "Java_com_epicgames_ue4_GameActivity_nativeSetWindowInfo");
  void (*set_startup)(void *, void *, int) = (void *)require_export(
      ue4, "Java_com_epicgames_ue4_GameActivity_nativeSetAndroidStartupState");
  void (*set_affinity)(void *, void *, int, int, int) =
      (void *)require_export(
          ue4, "Java_com_epicgames_ue4_GameActivity_nativeSetAffinityInfo");
  void (*set_config_rules)(void *, void *, void *) =
      (void *)require_export(
          ue4,
          "Java_com_epicgames_ue4_GameActivity_nativeSetConfigRulesVariables");
  void (*set_version)(void *, void *, void *, void *, void *, void *, void *) =
      (void *)require_export(
          ue4,
          "Java_com_epicgames_ue4_GameActivity_nativeSetAndroidVersionInformation");
  void (*set_obb)(void *, void *, void *, void *, int, int, void *) =
      (void *)require_export(ue4,
                             "Java_com_epicgames_ue4_GameActivity_nativeSetObbInfo");
  void (*set_surface)(void *, void *, int, int) = (void *)require_export(
      ue4, "Java_com_epicgames_ue4_GameActivity_nativeSetSurfaceViewInfo");
  void (*resume_main)(void *, void *) = (void *)require_export(
      ue4, "Java_com_epicgames_ue4_GameActivity_nativeResumeMainInit");
  void (*init_hmds)(void *, void *) = (void *)require_export(
      ue4, "Java_com_epicgames_ue4_GameActivity_nativeInitHMDs");
  jni_set_native_init_hmds(init_hmds);

  debugPrintf("bootstrap: activity setup begin\n");
  memset(&activity, 0, sizeof(activity));
  memset(&activity_callbacks, 0, sizeof(activity_callbacks));
  activity.callbacks = &activity_callbacks;
  activity.vm = fake_vm;
  activity.env = fake_env;
  activity.clazz = jni_make_object("com/epicgames/ue4/GameActivity");
  activity.internalDataPath = ".";
  activity.externalDataPath = ".";
  activity.sdkVersion = 29;
  activity.assetManager = (void *)1;
  activity.obbPath = "";
  debugPrintf("bootstrap: activity setup done clazz=%p callbacks=%p\n",
              activity.clazz, activity.callbacks);

  debugPrintf("bootstrap: input queue init begin\n");
  input_queue_init();
  debugPrintf("bootstrap: input queue init done\n");
  debugPrintf("bootstrap: ANativeActivity_onCreate begin\n");
  native_activity_on_create(&activity, NULL, 0);
  debugPrintf("bootstrap: ANativeActivity_onCreate done callbacks=%p\n",
              activity.callbacks);

  debugPrintf("bootstrap: JNI argument setup begin\n");
  void *internal = jni_make_string(".");
  void *external = jni_make_string(".");
  void *apk = jni_make_string("PES21.apk");
  void *project = jni_make_string("PesMobile");
  void *package = jni_make_string("jp.nyan2021.pesam");
  void *app_type = jni_make_string("");
  debugPrintf("bootstrap: JNI argument setup done\n");

  debugPrintf("bootstrap: nativeSetGlobalActivity begin\n");
  set_global(fake_env, activity.clazz, 1, internal, external, 0, apk);
  debugPrintf("bootstrap: nativeSetGlobalActivity done\n");
  debugPrintf("bootstrap: nativeSetWindowInfo begin\n");
  set_window(fake_env, activity.clazz, 0, 0);
  debugPrintf("bootstrap: nativeSetWindowInfo done\n");
  debugPrintf("bootstrap: nativeSetAndroidStartupState begin\n");
  set_startup(fake_env, activity.clazz, 0);
  debugPrintf("bootstrap: nativeSetAndroidStartupState done\n");
  debugPrintf("bootstrap: nativeSetAffinityInfo begin\n");
  set_affinity(fake_env, activity.clazz, 0, 0, 0);
  debugPrintf("bootstrap: nativeSetAffinityInfo done\n");
  debugPrintf("bootstrap: nativeSetConfigRulesVariables begin\n");
  set_config_rules(fake_env, activity.clazz, jni_make_string_array(0, NULL));
  debugPrintf("bootstrap: nativeSetConfigRulesVariables done\n");
  debugPrintf("bootstrap: nativeSetAndroidVersionInformation begin\n");
  set_version(fake_env, activity.clazz, jni_make_string("10"),
              jni_make_string("Nintendo"), jni_make_string("Switch"),
              jni_make_string("Horizon"), jni_make_string("en_US"));
  debugPrintf("bootstrap: nativeSetAndroidVersionInformation done\n");
  debugPrintf("bootstrap: nativeSetObbInfo begin\n");
  set_obb(fake_env, activity.clazz, project, package, 305030001, 0, app_type);
  debugPrintf("bootstrap: nativeSetObbInfo done\n");
  debugPrintf("bootstrap: nativeSetSurfaceViewInfo begin\n");
  set_surface(fake_env, activity.clazz, screen_width, screen_height);
  debugPrintf("bootstrap: nativeSetSurfaceViewInfo done\n");

  if (!activity.callbacks)
    fatal_error("UE4 did not install NativeActivity callbacks.");

  NWindow *window = nwindowGetDefault();
  nwindowSetDimensions(window, screen_width, screen_height);
  debugPrintf("bootstrap: window ready %p callbacks=%p\n", window,
              activity.callbacks);
  if (activity.callbacks->onStart) {
    debugPrintf("bootstrap: callback onStart begin\n");
    activity.callbacks->onStart(&activity);
    debugPrintf("bootstrap: callback onStart done\n");
  }
  if (activity.callbacks->onResume) {
    debugPrintf("bootstrap: callback onResume begin\n");
    activity.callbacks->onResume(&activity);
    debugPrintf("bootstrap: callback onResume done\n");
  }
  if (activity.callbacks->onNativeWindowCreated) {
    debugPrintf("bootstrap: callback onNativeWindowCreated begin\n");
    activity.callbacks->onNativeWindowCreated(&activity, window);
    debugPrintf("bootstrap: callback onNativeWindowCreated done\n");
  }
  if (activity.callbacks->onInputQueueCreated) {
    debugPrintf("bootstrap: callback onInputQueueCreated begin\n");
    activity.callbacks->onInputQueueCreated(&activity, &input_queue);
    debugPrintf("bootstrap: callback onInputQueueCreated done\n");
  }
  if (activity.callbacks->onWindowFocusChanged) {
    debugPrintf("bootstrap: callback onWindowFocusChanged begin\n");
    activity.callbacks->onWindowFocusChanged(&activity, 1);
    debugPrintf("bootstrap: callback onWindowFocusChanged done\n");
  }

  debugPrintf("bootstrap: nativeResumeMainInit begin\n");
  resume_main(fake_env, activity.clazz);
  debugPrintf("bootstrap: nativeResumeMainInit done\n");

  padConfigureInput(2, HidNpadStyleSet_NpadStandard);
  const Result joy_hold_rc =
      hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);
  debugPrintf("input: single Joy-Con horizontal hold rc=%08x\n", joy_hold_rc);
  debugPrintf("input: HID shared memory=%p\n", hidGetSharedmemAddr());
  debugPrintf("Android NativeActivity bootstrap complete.\n");
}
