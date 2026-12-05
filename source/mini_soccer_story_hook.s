    .text
    .align 2
    .global pes_story_camera_env_hook
    .type pes_story_camera_env_hook, %function

// CameraControl::ChangeCamera after locking MatchInfo, CursorInfo, MatchEnv.
// x8 holds MatchEnv, x22 MatchInfo, and [sp,#0x58] CursorInfo. No caller-saved
// registers, flags or SIMD values are live here except the displaced x8 value.
pes_story_camera_env_hook:
    adrp x17, story_lab_phase
    add x17, x17, #:lo12:story_lab_phase
    ldar w17, [x17]
    tbz w17, #1, .Lstory_camera_store // PLAYER=2 or OUT=3
    sub sp, sp, #0x10
    str x30, [sp, #8]
    mov x0, x8
    mov x1, x22
    ldr x2, [sp, #0x68]
    ldr x3, [x19]
    bl pes_story_camera_env
    mov x8, x0
    ldr x30, [sp, #8]
    add sp, sp, #0x10

.Lstory_camera_store:
    str x8, [sp, #8]
    ldrb w8, [x19, #0x538]
    cbnz w8, .Lstory_camera_registered
    ldr x8, [x19, #0x530]
    adrp x17, story_lab_camera_env_resume
    ldr x17, [x17, #:lo12:story_lab_camera_env_resume]
    br x17

.Lstory_camera_registered:
    adrp x17, story_lab_camera_env_registered
    ldr x17, [x17, #:lo12:story_lab_camera_env_registered]
    br x17
    .size pes_story_camera_env_hook, .-pes_story_camera_env_hook

    .align 2
    .global pes_story_montage_format_hook
    .type pes_story_montage_format_hook, %function

// LoadMontageFace formats its UE asset identifier from UTF-16 x1. The shared
// editor head lives in BaseAssets, while other montage heads use Montage.
pes_story_montage_format_hook:
    cmp w8, #5
    b.lt .Lstory_montage_original
    ldr x17, [x1]
    movz x16, #0x0066
    movk x16, #0x006e, lsl #16
    movk x16, #0x0078, lsl #32
    movk x16, #0x005f, lsl #48
    cmp x17, x16
    b.ne .Lstory_montage_original
    adrp x0, story_profile_montage_base_format
    add x0, x0, #:lo12:story_profile_montage_base_format
    b .Lstory_montage_resume
.Lstory_montage_original:
    adrp x0, story_profile_montage_format
    ldr x0, [x0, #:lo12:story_profile_montage_format]
.Lstory_montage_resume:
    add x8, sp, #0x10
    mov x2, x1
    adrp x17, story_profile_montage_resume
    ldr x17, [x17, #:lo12:story_profile_montage_resume]
    br x17
    .size pes_story_montage_format_hook, .-pes_story_montage_format_hook
