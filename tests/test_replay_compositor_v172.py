"""Exercise framebuffer attachment reuse and intermediate camera passes."""
from pathlib import Path
import re
import shutil

import pytest

from test_result_flow import build_and_run, function

ROOT = Path(__file__).resolve().parents[1]


def test_replay_reuses_framebuffer_with_new_color_attachment():
    compiler = shutil.which('gcc')
    if not compiler:
        pytest.skip('Host GCC required')
    source = (ROOT / 'source/imports.c').read_text()
    experiment = re.search(r'typedef struct \{\s*int matched;.*?\} GLComposeExperiment;', source, re.S)[0]
    cache = source[source.index('static struct {\n  void *key;'):source.index('static __thread int g_mc_tls_slot')]
    build_and_run(compiler, r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef unsigned GLuint, GLenum;
typedef int GLint, GLsizei;
typedef void *EGLDisplay, *EGLSurface, *EGLContext;
#define MC_SLOTS 1
#define GL_FRAMEBUFFER 1
#define GL_DRAW_FRAMEBUFFER 2
#define GL_READ_FRAMEBUFFER 3
#define GL_COLOR_ATTACHMENT0 4
#define GL_DEPTH_ATTACHMENT 5
#define GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE 6
#define GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME 7
#define GL_TEXTURE 8
#define GL_NONE 0
static int mc_current_slot(void) { return 0; }
static unsigned attachment = 22, actual_draw_fbo, queries;
static int has_depth = 1;
static void glBindFramebuffer(GLenum target, GLuint fbo) {
  if (target != GL_READ_FRAMEBUFFER) actual_draw_fbo = fbo;
}
static void glGetFramebufferAttachmentParameteriv(GLenum target, GLenum item,
                                                 GLenum field, GLint *value) {
  assert(target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER);
  assert(actual_draw_fbo == 44 || actual_draw_fbo == 45);
  ++queries;
  *value = item == GL_DEPTH_ATTACHMENT ? 9 * has_depth :
      field == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE ? GL_TEXTURE : attachment;
}
''' + experiment + cache + '\n' + function(source, 'glBindFramebuffer_diag')
        + function(source, 'gl_diag_prepare_compose_experiment') + r'''
int main(void) {
  const int widths[] = {960, 1280, 1920}, heights[] = {540, 720, 1080};
  for (unsigned resolution = 0; resolution < 3; ++resolution) {
    memset(g_mc, 0, sizeof(g_mc));
    g_mc[0].viewport[2] = widths[resolution];
    g_mc[0].viewport[3] = heights[resolution];
    for (unsigned frame = 0; frame < 90; ++frame) {
      attachment = 22 + frame % 3;
      glBindFramebuffer_diag(GL_FRAMEBUFFER, 44);
      glBindFramebuffer_diag(GL_READ_FRAMEBUFFER, 99);
      assert(g_mc[0].framebuffer == 44 && actual_draw_fbo == 44);
      glBindFramebuffer_diag(GL_FRAMEBUFFER, 0);
      g_mc[0].texture2d[0] = attachment;
      g_mc[0].texture2d[1] = 0;
      GLComposeExperiment e = gl_diag_prepare_compose_experiment(3);
      assert(e.matched && e.texture == attachment && e.source_framebuffer == 44);
      assert(!gl_diag_prepare_compose_experiment(3).matched);
    }
    attachment = 0;
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 44);
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 0);
    assert(!g_mc[0].scene_texture && !g_mc[0].scene_compose_pending);
    assert(!gl_diag_prepare_compose_experiment(3).matched);
    assert(actual_draw_fbo == 0);

    // A celebration camera can chain a color-only pass before presenting.
    attachment = 42;
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 44);
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 45);
    attachment = 43;
    has_depth = 0;
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 0);
    g_mc[0].texture2d[0] = 42;
    assert(!gl_diag_prepare_compose_experiment(6).matched);
    ++g_mc[0].viewport[2];
    assert(!gl_diag_prepare_compose_experiment(3).matched);
    --g_mc[0].viewport[2];
    GLComposeExperiment e = gl_diag_prepare_compose_experiment(3);
    assert(e.matched && e.texture == 42 && e.source_framebuffer == 44);
    assert(!gl_diag_prepare_compose_experiment(3).matched);

    // The old record cannot be used if the camera reattaches another texture.
    has_depth = 1;
    attachment = 42;
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 44);
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 45);
    has_depth = 0;
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 44);
    has_depth = 1;
    attachment = 43;
    glBindFramebuffer_diag(GL_FRAMEBUFFER, 0);
    assert(!gl_diag_prepare_compose_experiment(3).matched);
  }
  assert(queries == 864); // Reuse the one attachment inspection per departure.
}
''')
