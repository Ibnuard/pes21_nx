"""Both pitch halves must reach the existing world-space weather receiver.

The regression is a missing mirrored Low material allowlist, not snow noise
or particle coverage. Native material fixtures stay local and optional.
"""
from pathlib import Path
import hashlib
import re
import shutil
import subprocess
import sys

import pytest

from test_night_lighting_policy import shader_sources
from test_result_flow import build_and_run, function

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from stadium_lite_preview import host_math

NATIVE = ROOT / 'local-debug/pitch-recreate/native/PesMobile/Content/Assets/bg_lighting_AM1/Materials'
RIGHT = ('MI_Pitch_Low_R', 'MI_Pitch_Default_night_Low_R')
RIGHT_SHA = '902e2ab6768804d805fd477a9083780c48214f16a454ccf1ca74924b9aa4da41'


@pytest.fixture
def shader_hook(tmp_path):
    cc = shutil.which('gcc')
    if not cc:
        pytest.skip('Host C compiler unavailable')
    source = tmp_path / 'hook.c'
    exe = source.with_suffix('.exe')
    hook = function((ROOT / 'source/imports.c').read_text(), 'glShaderSource_pitch')
    source.write_text('#include "stadium_lighting_policy.h"\n'
        '#include "stadium_atmosphere.h"\n'
        'typedef unsigned GLuint;typedef int GLsizei;typedef int GLint;typedef char GLchar;\n'
        '#define debugPrintf(...) ((void)0)\n'
        'static void glShaderSource(GLuint s,GLsizei n,const GLchar*const*t,const GLint*l) {'
        '(void)s;for(int i=0;i<n;i++)fwrite(t[i],1,l&&l[i]>=0?(size_t)l[i]:strlen(t[i]),stdout);}\n'
        + hook + '\nint main(int argc,char**argv){(void)argv;char s[262144];'
        'size_t n=fread(s,1,sizeof(s)-1,stdin);s[n]=0;const char*p[2]={s,s+n/2};'
        'int l[2]={(int)(n/2),(int)(n-n/2)};'
        'if(argc>1)glShaderSource_pitch(1,2,p,l);'
        'else {l[0]=(int)n;glShaderSource_pitch(1,1,p,l);}return 0;}')
    subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-I',
                    str(ROOT / 'source'), str(source), '-o', str(exe)],
                   check=True, capture_output=True)
    return exe


def transform(exe, source, segmented=False):
    return subprocess.check_output([str(exe), *(['segmented'] if segmented else [])],
                                   input=source).replace(b'\r\n', b'\n')


def exact_bytes(actual, expected):
    # Do not dump complete proprietary shader bodies in a failing test report.
    assert hashlib.sha256(actual).digest() == hashlib.sha256(expected).digest()


def owned_material(name):
    path = NATIVE / (name + '.uexp')
    if not path.is_file():
        pytest.skip('Optional legally supplied native pitch shader fixture unavailable: ' + name)
    return path


@pytest.mark.parametrize('name', RIGHT)
def test_mirrored_half_reaches_weather_without_rewriting_native_pitch(shader_hook, name):
    path = owned_material(name)
    assert hashlib.sha256(path.read_bytes()).hexdigest() == RIGHT_SHA
    changed = skipped = 0
    for source in shader_sources(path):
        source = source.replace(b'\r\n', b'\n')
        result = transform(shader_hook, source)
        if b'View_BufferSizeAndInvSize' not in source:
            # Preserve the same non-screen variants excluded on the left.
            exact_bytes(result, source)
            skipped += 1
            continue
        body = result.split(b'void main()', 1)[1]
        original = source.split(b'void main()', 1)[1]
        assert body.count(b'nxPitchWeather(') == 1
        assert body.count(b'nxRainMist(') == 1
        assert body.index(b'out_Target0.xyzw = ') < body.index(b'nxPitchWeather(')
        assert b'nxPitchWeather(out_Target0.xyz*nxRainLightScale(),nxWeatherWorld)' in body
        assert b'in_TEXCOORD8.xyz-View_PreViewTranslation' in body
        assert b'nxPitchMowing' not in body
        assert b'nxPitchCloud' not in body
        assert b'nxRoofLight' not in body
        # Negative-U diffuse, detail, native lighting, alpha and depth survive.
        assert body.count(b'vec2(-1.000000e+00,1.000000e+00)') == 1
        restored = re.sub(rb'\n\thighp vec3 nxWeatherWorld=[^\n]+;\n'
                          rb'(?:\tout_Target0.xyz=[^\n]+;\n)+', b'', body)
        restored = restored.replace(b'\n\tout_Target0.xyz=nxRainMist(out_Target0.xyz,'
                                    b'in_TEXCOORD8.xyz-View_PreViewTranslation,'
                                    b'View_WorldCameraOrigin);\n', b'')
        exact_bytes(restored, original)
        exact_bytes(transform(shader_hook, result), result)
        exact_bytes(transform(shader_hook, source, segmented=True), source)
        # An adjacent unreviewed body must not inherit the material allowlist.
        exact_bytes(transform(shader_hook, source + b'// unreviewed'), source + b'// unreviewed')
        changed += 1
    assert (changed, skipped) == (18, 2)


def test_existing_day_and_night_receivers_keep_their_weather_route(shader_hook):
    for name, expected in (('M_Pitch_Default', 20), ('M_Pitch_Default_night', 20),
                           ('M_Pitch_Default_night_Low', 18)):
        changed = 0
        for source in shader_sources(owned_material(name)):
            body = transform(shader_hook, source).split(b'void main()', 1)[1]
            if b'nxPitchWeather' not in body:
                assert b'View_BufferSizeAndInvSize' not in source
                continue
            assert body.count(b'nxPitchWeather(') == 1
            assert body.count(b'nxPitchMowing(') == 1
            assert body.count(b'nxPitchCloud(') == 1
            changed += 1
        assert changed == expected


def test_world_snow_covers_each_half_and_dry_modes_remain_exact():
    cc = shutil.which('g++')
    if not cc:
        pytest.skip('Host C++ compiler unavailable')
    build_and_run(cc, host_math() + r'''
static void same(vec3 a,vec3 b){assert(a.r==b.r&&a.g==b.g&&a.b==b.b);}
int main(){
 const vec3 grass(.06,.18,.025),paint(.7,.7,.7),camera(0,-7000,5000);
 // Test the emitted final receiver, including its existing light multiplier.
 for(int day=0;day<2;day++)for(int weather=0;weather<3;weather++)
 for(int winter=0;winter<2;winter++){
  nxDayStadium=day;nxStadiumClimate=vec4(weather,winter,0,1);nxUpdateLightUniforms();
  int count[2]={0,0},covered[2]={0,0};
  for(int y=-3300;y<3300;y+=60)for(int x=-5190;x<5190;x+=60){
   vec3 world(x,y,0),lit=grass*nxRainLightScale();
   vec3 surface=nxPitchWeather(lit,world);
   if(weather<2){
    same(surface,grass);
    same(nxRainMist(surface,world,camera),grass);
   }else if(!winter){
    vec2 cover=nxWeatherCoverage(world);
    same(surface,lit*(.91-cover.x*.40)); // wet only; no Summer snow
   }else{
    int side=x>0;
    ++count[side];covered[side]+=nxWeatherCoverage(world).y>.12f;
    assert(surface.b+.000001f>=lit.b*(.99f-nxWeatherCoverage(world).x*.14f));
    same(nxPitchWeather(paint,world),paint);
    // A mirrored material UV never enters world noise; camera rebasing also
    // reconstructs the same point on either half before the receiver call.
    vec3 translation(10000,-20000,3000);
    vec3 rebuilt=(world+translation)-translation;
    same(nxPitchWeather(lit,rebuilt),surface);
   }
  }
  if(weather==2&&winter)for(int side=0;side<2;side++){
   assert(covered[side]>count[side]*.10f);
   assert(covered[side]<count[side]*.40f);
  }
  same(nxPitchWeather(grass,vec3(5500,0,0)),grass);
  same(nxPitchWeather(grass,vec3(0,3600,0)),grass);
  same(nxPitchWeather(grass,vec3(0,0,170)),grass);
 }
}
''')


def test_mirrored_shader_compiles_in_both_clip_spaces(shader_hook, tmp_path):
    validator = ROOT / 'local-debug/day-roof-grass-v1/validator/glslang.exe'
    if not validator.is_file():
        pytest.skip('Optional local GLSL compiler unavailable')
    count = 0
    for index, source in enumerate(shader_sources(owned_material(RIGHT[0]))):
        if b'View_BufferSizeAndInvSize' not in source:
            continue
        candidate = transform(shader_hook, source)
        for clip in (0, 1):
            for label, body in (('native', source), ('candidate', candidate)):
                defines = (f'\n#define HLSLCC_DX11ClipSpace {clip}\n'
                           '#define INTERFACE_LOCATION(X) layout(location=X)\n').encode()
                at = body.index(b'\n')
                path = tmp_path / f'{index}-{label}-{clip}.frag'
                path.write_bytes(body[:at] + defines + body[at:])
                result = subprocess.run([str(validator), '-S', 'frag', str(path)],
                                        capture_output=True, text=True)
                assert result.returncode == 0, result.stdout + result.stderr
                count += 1
    assert count == 72
