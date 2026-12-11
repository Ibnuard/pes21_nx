"""Replay context registry ownership and private fallback-program lifetime.

Native EGL/GL calls are modeled; these tests establish wrapper boundaries,
not the cause of missing players on a physical Switch after an update.
"""
from pathlib import Path
import shutil
import subprocess

import pytest
from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]


def context_harness():
    source = (ROOT / 'source/imports.c').read_text()
    registry = source[source.index('#define MC_SLOTS'):source.index('// ---------------------------------------------------------------------------', source.index('#define MC_SLOTS'))]
    registry = registry[:registry.index('static inline void *mc_thread_key')]
    prelude = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
typedef void *EGLDisplay,*EGLSurface,*EGLContext,*EGLConfig;
typedef int EGLBoolean,EGLint,GLint,GLsizei;typedef unsigned GLuint,GLenum;
#define EGL_NO_CONTEXT ((void*)0)
#define EGL_NO_SURFACE ((void*)0)
#define EGL_TRUE 1
#define EGL_SUCCESS 0x3000
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define GL_VERTEX_SHADER 1
#define GL_FRAGMENT_SHADER 2
#define GL_LINK_STATUS 3
#define GL_TRUE 1
#define GL_FALSE 0
static __thread void *key,*driver_context;
static __thread GLuint driver_program;
static int use_barrier,arrivals,fail_make,fail_destroy,driver_calls,overlay_forgets,compiles,fail_compile;
static pthread_mutex_t barrier_mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t barrier_cond=PTHREAD_COND_INITIALIZER;
static struct {int valid;} roof_uniforms[1];
static unsigned gl_upload_budget;
static EGLSurface main_window_surface;
static void *main_present_window;
static EGLContext next_context=(void*)100;
typedef struct {int magic;} FakePbuffer;
#define debugPrintf(...) ((void)0)
static void *mc_thread_key(void){return key;}
static EGLContext eglGetCurrentContext(void){return driver_context;}
static EGLint eglGetError(void){return 0x3001;}
static FakePbuffer *fake_pbuffer(EGLSurface value){(void)value;return NULL;}
static void gl_log_context_once(EGLContext value){(void)value;}
static void gl_state_cache_reset(void){}
static void nx_upload_forget(void *budget,uintptr_t ctx){(void)budget;(void)ctx;}
static void overlay_context_destroyed(void *ctx){assert(ctx);overlay_forgets++;}
static EGLBoolean eglMakeCurrent(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext ctx){
 (void)d;(void)draw;(void)read;
 __atomic_add_fetch(&driver_calls,1,__ATOMIC_RELAXED);
 if(fail_make)return 0;
 if(use_barrier){
  pthread_mutex_lock(&barrier_mutex);arrivals++;
  if(arrivals==2)pthread_cond_broadcast(&barrier_cond);
  while(arrivals<2)pthread_cond_wait(&barrier_cond,&barrier_mutex);
  pthread_mutex_unlock(&barrier_mutex);
 }
 driver_context=ctx;driver_program=0;return 1;
}
static EGLBoolean eglDestroyContext(EGLDisplay d,EGLContext ctx){(void)d;(void)ctx;return !fail_destroy;}
static EGLContext eglCreateContext(EGLDisplay d,EGLConfig c,EGLContext share,const EGLint *attrs){(void)d;(void)c;(void)share;(void)attrs;return next_context;}
static EGLint egl_attrib_value(const EGLint *attrs,EGLint name,EGLint fallback){(void)attrs;(void)name;return fallback;}
static EGLBoolean eglDestroySurface(EGLDisplay d,EGLSurface surface){(void)d;(void)surface;return !fail_destroy;}
static GLuint gl_diag_compile_fallback_shader(GLenum type,const char *src){assert(type&&src);compiles++;return fail_compile?0:20+compiles;}
static GLuint glCreateProgram(void){return 100+compiles;}
static void glAttachShader(GLuint p,GLuint s){assert(p&&s);}
static void glLinkProgram(GLuint p){assert(p);}
static void glGetProgramiv(GLuint p,GLenum kind,GLint *value){assert(p&&kind==GL_LINK_STATUS);*value=GL_TRUE;}
static GLint glGetUniformLocation(GLuint p,const char *name){assert(p&&name);return 1;}
static void glGetProgramInfoLog(GLuint p,GLsizei size,GLsizei *length,char *log){(void)p;(void)size;(void)length;(void)log;assert(0);}
static void glDeleteProgram(GLuint p){assert(p);}
static void glDeleteShader(GLuint s){assert(s);}
'''
    fallback_start = source.index('#define GL_FALLBACK_PROGRAM_SLOTS')
    fallback_end = source.index('static GLuint gl_diag_compile_fallback_shader', fallback_start)
    fallback = source[fallback_start:fallback_end]
    return prelude + registry + '\n' + function(source, 'mc_current_slot') + '\n' + fallback + '\n' + '\n'.join(
        function(source, name) for name in (
            'gl_diag_get_fallback_program', 'gl_forget_context', 'eglCreateContext_compat', 'eglMakeCurrent_dedup', 'eglDestroyContext_cache',
            'eglDestroySurface_cache'))


def run(tmp_path, body):
    compiler = shutil.which('gcc') or shutil.which('clang')
    if not compiler:
        pytest.skip('Host C compiler required')
    cfile, exe = tmp_path / 'context.c', tmp_path / 'context.exe'
    cfile.write_text(context_harness() + body)
    build = subprocess.run([compiler, '-std=c11', '-pthread', str(cfile), '-o', str(exe)], capture_output=True, text=True)
    assert build.returncode == 0, build.stdout + build.stderr
    result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
    assert result.returncode == 0, result.stdout + result.stderr


def test_simultaneous_first_make_current_preserves_both_thread_owners(tmp_path):
    run(tmp_path, r'''
static void *bind(void *value){
 key=value;assert(eglMakeCurrent_dedup((void*)1,(void*)2,(void*)2,(void*)((uintptr_t)value+100)));return NULL;
}
int main(void){
 pthread_t a,b;use_barrier=1;
 assert(!pthread_create(&a,NULL,bind,(void*)1));assert(!pthread_create(&b,NULL,bind,(void*)2));
 assert(!pthread_join(a,NULL));assert(!pthread_join(b,NULL));
 key=(void*)1;int first=mc_current_slot();key=(void*)2;int second=mc_current_slot();
 assert(first>=0&&second>=0&&first!=second);assert(driver_calls==2);return 0;
}
''')


def test_context_change_clears_old_compositor_names_and_failure_preserves_owner(tmp_path):
    run(tmp_path, r'''
int main(void){
 key=(void*)1;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));int slot=mc_current_slot();
 g_mc[slot].program=77;g_mc[slot].framebuffer=22;g_mc[slot].texture2d[1]=55;
 g_mc[slot].scene_compose_pending=1;g_mc[slot].completed_scene[0].texture=55;
 fail_make=1;assert(!eglMakeCurrent_dedup((void*)1,0,0,(void*)200));
 assert(g_mc[slot].ctx==(void*)100&&g_mc[slot].program==77&&g_mc[slot].scene_compose_pending);
 fail_make=0;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)200));slot=mc_current_slot();
 assert(g_mc[slot].ctx==(void*)200&&!g_mc[slot].program&&!g_mc[slot].framebuffer);
 assert(!g_mc[slot].texture2d[1]&&!g_mc[slot].scene_compose_pending&&!g_mc[slot].completed_scene[0].texture);
 return 0;
}
''')


def test_failed_destroy_retains_tracking_successful_destroy_reuses_handle_fresh(tmp_path):
    run(tmp_path, r'''
int main(void){
 key=(void*)1;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));int slot=mc_current_slot();
 g_mc[slot].program=77;GLFallbackProgram *first=gl_diag_get_fallback_program();assert(first&&first->program&&compiles==2);
 fail_destroy=1;assert(!eglDestroyContext_cache((void*)1,(void*)100));
 assert(mc_current_slot()==slot&&g_mc[slot].program==77&&!overlay_forgets);
 assert(gl_diag_get_fallback_program()==first&&compiles==2);
 fail_destroy=0;assert(eglDestroyContext_cache((void*)1,(void*)100));assert(!overlay_forgets);
 assert(mc_current_slot()==slot&&g_mc[slot].program==77&&g_mc[slot].context_retired);
 assert(gl_diag_get_fallback_program()==first&&compiles==2); // Still-current native context can draw.
 fail_make=1;assert(!eglMakeCurrent_dedup((void*)1,0,0,(void*)200));
 assert(mc_current_slot()==slot&&g_mc[slot].context_retired&&gl_diag_get_fallback_program()==first);
 fail_make=0;
 assert(eglMakeCurrent_dedup((void*)1,0,0,EGL_NO_CONTEXT));assert(overlay_forgets==1);
 assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));
 GLFallbackProgram *again=gl_diag_get_fallback_program();assert(again&&again->program&&compiles==4);
 return 0;
}
''')


def test_full_thread_registry_does_not_evict_an_active_owner(tmp_path):
    run(tmp_path, r'''
int main(void){
 for(uintptr_t i=1;i<=MC_SLOTS;i++){key=(void*)i;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)(i+100)));}
 key=(void*)99;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)999));assert(mc_current_slot()<0);
 key=(void*)1;assert(mc_current_slot()>=0);assert(g_mc[mc_current_slot()].ctx==(void*)101);
 return 0;
}
''')


def test_release_and_transfer_context_clear_prior_thread_tracking(tmp_path):
    run(tmp_path, r'''
int main(void){
 key=(void*)1;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));int slot=mc_current_slot();
 g_mc[slot].program=55;
 assert(eglMakeCurrent_dedup((void*)1,0,0,EGL_NO_CONTEXT));assert(mc_current_slot()<0);
 key=(void*)2;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));
 assert(mc_current_slot()>=0&&!g_mc[mc_current_slot()].program);
 int calls=driver_calls;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));assert(calls==driver_calls);
 return 0;
}
''')


def test_recycled_handle_does_not_retain_failed_private_shader_attempt(tmp_path):
    run(tmp_path, r'''
int main(void){
 key=(void*)1;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));
 fail_compile=1;GLFallbackProgram *first=gl_diag_get_fallback_program();assert(first&&!first->program&&compiles==2);
 assert(gl_diag_get_fallback_program()==first&&compiles==2);
 assert(eglDestroyContext_cache((void*)1,(void*)100));fail_compile=0;
 assert(eglMakeCurrent_dedup((void*)1,0,0,EGL_NO_CONTEXT));
 assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));
 GLFallbackProgram *again=gl_diag_get_fallback_program();assert(again&&again->program&&compiles==4);
 return 0;
}
''')


def test_failed_surface_destroy_preserves_owner_and_main_window(tmp_path):
    run(tmp_path, r'''
int main(void){
 key=(void*)1;main_window_surface=(void*)2;
 assert(eglMakeCurrent_dedup((void*)1,(void*)2,(void*)2,(void*)100));int slot=mc_current_slot();
 g_mc[slot].program=55;fail_destroy=1;
 assert(!eglDestroySurface_cache((void*)1,(void*)2));
 assert(mc_current_slot()==slot&&g_mc[slot].program==55&&main_window_surface==(void*)2);
 fail_destroy=0;assert(eglDestroySurface_cache((void*)1,(void*)2));
 assert(mc_current_slot()==slot&&g_mc[slot].program==55&&g_mc[slot].draw_retired);
 assert(main_window_surface==EGL_NO_SURFACE);
 assert(eglMakeCurrent_dedup((void*)1,0,0,EGL_NO_CONTEXT));assert(mc_current_slot()<0);return 0;
}
''')


def test_new_context_creation_invalidates_old_handle_outside_full_thread_table(tmp_path):
    run(tmp_path, r'''
int main(void){
 for(uintptr_t i=1;i<=MC_SLOTS;i++){key=(void*)i;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)(i+200)));}
 key=(void*)99;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));assert(mc_current_slot()<0);
 GLFallbackProgram *first=gl_diag_get_fallback_program();assert(first&&first->program&&compiles==2);
 assert(eglDestroyContext_cache((void*)1,(void*)100));
 assert(gl_diag_get_fallback_program()==first&&compiles==2); // Deferred while still current, even untracked.
 assert(eglMakeCurrent_dedup((void*)1,0,0,EGL_NO_CONTEXT));
 assert(eglCreateContext_compat((void*)1,(void*)2,0,NULL)==(void*)100);
 assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));
 assert(gl_diag_get_fallback_program()->program&&compiles==4);return 0;
}
''')


def test_destroying_another_context_preserves_current_compositor_and_private_program(tmp_path):
    run(tmp_path, r'''
int main(void){
 key=(void*)1;assert(eglMakeCurrent_dedup((void*)1,0,0,(void*)100));int slot=mc_current_slot();
 g_mc[slot].program=77;GLFallbackProgram *first=gl_diag_get_fallback_program();assert(first&&first->program);
 assert(eglDestroyContext_cache((void*)1,(void*)200));
 assert(mc_current_slot()==slot&&g_mc[slot].program==77&&!g_mc[slot].context_retired);
 assert(gl_diag_get_fallback_program()==first&&compiles==2);return 0;
}
''')
