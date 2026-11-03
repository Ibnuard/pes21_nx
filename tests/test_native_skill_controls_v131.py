"""Physical controller -> native sampling -> directional skill regression."""
from pathlib import Path
import ctypes
import faulthandler
import math
import os
import shutil
import struct
import subprocess

import pytest
from test_gameplan_editor import function
from test_native_skill_controls_v130 import (NativeImage, SkillOracle, native_image,
    adapter, admission_objects, fnv, pad, stick, SEMI_STEPS, HEEL_STEPS)

ROOT = Path(__file__).resolve().parents[1]


@pytest.fixture(scope="module")
def physical_pipeline(tmp_path_factory):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for physical input pipeline")
    folder = tmp_path_factory.mktemp("physical-skill-input")
    code = r'''
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint64_t u64;
typedef struct { int32_t x,y; } HidAnalogStickState;
#define PES_CONTROLLER_PROFILE_FULL 0
static uint64_t cobra_pad_input, cobra_pad_input_p2;
static uint32_t cobra_pad_right_input, cobra_pad_right_input_p2;
static uint32_t cobra_pad_connected, cobra_pad_connected_p2;
static unsigned char pads[2][512];
static void *get_pad(uint32_t port) { return port<2 ? pads[port] : 0; }
static void *(*cobra_pad_get_pad)(uint32_t) = get_pad;
int pes_controller_native_pad_lab_active(void) { return 1; }
int pes_controller_native_pad_lab_two_player(void) { return 1; }
int android_controller_profile(unsigned port) { return PES_CONTROLLER_PROFILE_FULL; }
void pes_controller_native_pad_lab_route_camera_stick(unsigned p,int j,int c,uint32_t *b,
  int32_t *x,int32_t *y,int32_t *rx,int32_t *ry) {}
void pes_controller_native_pad_lab_debug_input(unsigned p,uint32_t b,int32_t x,int32_t y,
  int32_t rx,int32_t ry,int c) {}
'''
    for i, name in enumerate(["B", "A", "Y", "X", "L", "ZL", "StickL", "R", "ZR",
        "StickR", "Up", "Down", "Left", "Right", "Plus", "Minus", "AnySL", "AnySR"]):
        code += f"#define HidNpadButton_{name} (1ull << {i})\n"
    source = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    android = (ROOT / "source/android_shim.c").read_text(encoding="utf-8")
    for name in ["clamp_pad_value", "cobra_pad_set_native_input_for_port", "cobra_pad_prime_native_port"]:
        code += function(source, name)
    for name in ["native_lab_map_hid_buttons", "emit_native_lab_pad_input"]:
        code += function(android, name)
    code += r'''
void *memcpy(void *dest,const void *src,size_t size) {
  unsigned char *d=dest;const unsigned char *s=src;
  for(size_t i=0;i<size;++i)d[i]=s[i];return dest;
}
void *physical_frame(unsigned port,uint64_t buttons,int x,int y,int rx,int ry,int connected) {
  HidAnalogStickState left={x,y},right={rx,ry};
  emit_native_lab_pad_input(port,&left,&right,connected,buttons);
  cobra_pad_prime_native_port(port);return pads[port];
}
'''
    cfile = folder / "physical.c"
    library = folder / ("physical.dll" if os.name == "nt" else "physical.so")
    cfile.write_text(code, encoding="utf-8")
    flags = ["-nostdlib", "-Wl,--entry,0"] if os.name == "nt" else []
    subprocess.run([compiler,"-shared","-std=c11","-O2","-fno-builtin",*flags,
                    str(cfile),"-o",str(library)],check=True,capture_output=True,text=True)
    dll_dir = os.add_dll_directory(str(Path(compiler).parent)) if os.name == "nt" else None
    faults = faulthandler.is_enabled()
    if os.name == "nt" and faults: faulthandler.disable()
    lib=ctypes.CDLL(str(library));lib._dll_dir=dll_dir
    lib.physical_frame.argtypes=[ctypes.c_uint,ctypes.c_uint64]+[ctypes.c_int]*5
    lib.physical_frame.restype=ctypes.c_void_p
    try:yield lib
    finally:
        if os.name == "nt" and faults:faulthandler.enable()


class PhysicalSkillOracle(SkillOracle):
    def __init__(self,image,pipeline):
        super().__init__(image)
        self.pipeline=pipeline
        self.sample_unit=self.DATA+0x19000
        self.pad=self.DATA+0x1a000
        self.config=self.DATA+0x1b000
        for address,size in [(0x6818bc4,940),(0x77dd404,144),(0x77dd2dc,8),
                             (0x77dd2e4,60)]:self.native(address,size)
        for plt,target in [(0x39058c0,0x77dd2dc),(0x37e2cb0,0x77dd2e4),
                           (0x38c5590,0x77dd404)]:self.redirect(plt,target)
        for plt in (0x38236c0,0x388a490,0x389bf30):self.native(plt,4)
        def ret(value):
            self.uc.reg_write(self.reg.UC_ARM64_REG_X0,value)
            self.uc.reg_write(self.reg.UC_ARM64_REG_PC,self.uc.reg_read(self.reg.UC_ARM64_REG_LR))
        self.stubs[0x38236c0]=lambda:ret(self.pad)
        self.stubs[0x388a490]=lambda:ret(0)  # Native LS analog mode, no D-pad conversion.
        def atan2():
            f=lambda reg:struct.unpack('<f',struct.pack('<I',self.uc.reg_read(reg)))[0]
            value=math.atan2(f(self.reg.UC_ARM64_REG_S0),f(self.reg.UC_ARM64_REG_S1))
            self.uc.reg_write(self.reg.UC_ARM64_REG_S0,struct.unpack('<I',struct.pack('<f',value))[0])
            self.uc.reg_write(self.reg.UC_ARM64_REG_PC,self.uc.reg_read(self.reg.UC_ARM64_REG_LR))
        self.stubs[0x389bf30]=atan2
        # Native global platform object says the controller is not touch-only.
        self.native(0x9583548,8)
        self.uc.mem_write(0x9583548,struct.pack('<Q',self.DATA+0x1c000))
        self.uc.mem_write(self.DATA+0x1c000,struct.pack('<Q',self.DATA+0x1c008))
        self.uc.mem_write(self.DATA+0x1c008,struct.pack('<Q',self.DATA+0x1d000))
        self.uc.mem_write(self.DATA+0x1d2f8,struct.pack('<Q',self.STOP+0x100))
        self.stubs[self.STOP+0x100]=lambda:ret(0)

    def sample(self,x=0,y=0,rx=0,ry=0,buttons=0,port=0,connected=1):
        native=self.pipeline.physical_frame(port,buttons,x,y,rx,ry,connected)
        self.uc.mem_write(self.pad,ctypes.string_at(native,512))
        self.run(0x6818bc4,(self.sample_unit,port,self.config,0))

    def history(self,count=30):
        head=struct.unpack('<I',self.uc.mem_read(self.sample_unit+0x7d0,4))[0]
        return [struct.unpack('<Iffff',self.uc.mem_read(self.sample_unit+((head-i)%100)*20,20))
                for i in range(count)]


def test_real_physical_axes_reach_native_stick_history(native_image,physical_pipeline):
    o=PhysicalSkillOracle(native_image,physical_pipeline)
    for rx,ry,angle in [(0,-32767,0),(32767,0,90),(0,32767,180),(-32767,0,270)]:
        o.sample(0,-32767,rx,ry)
        keys,la,lp,ra,rp=o.history(1)[0]
        assert (la,lp,ra,rp)==(0,1,angle,1)


def test_v130_requires_new_left_stick_edge_after_right_stick(native_image,physical_pipeline):
    o=PhysicalSkillOracle(native_image,physical_pipeline)
    for _ in range(30):o.sample(0,-32767)
    o.sample(0,-32767,0,-32767)
    assert o.main(SEMI_STEPS,o.history(),kind=2)==(0,44)
    o.sample(0,0,0,-32767)
    o.sample(0,-32767,0,-32767)
    assert o.main(SEMI_STEPS,o.history(),kind=2)==(0x5c,2)


def test_native_held_left_step_accepts_real_steering_without_synthetic_history(native_image,physical_pipeline):
    o=PhysicalSkillOracle(native_image,physical_pipeline)
    for _ in range(30):o.sample(0,-32767)
    before=o.history()
    # Only native LS command predicate changes: CLICK -> PRESS_INTERVAL.
    adapted=[SEMI_STEPS[0],stick(0,kind=3),SEMI_STEPS[2]]
    assert o.main(adapted,before,kind=2)==(0,44)
    o.sample(0,-32767,0,-32767)
    assert o.main(adapted,o.history(),kind=2)==(0x5c,2)


MAIN = ctypes.CFUNCTYPE(ctypes.c_uint32,ctypes.c_void_p,ctypes.c_void_p,ctypes.c_uint32)


@pytest.fixture
def skill_adapter(adapter):
    adapter.native_skill_controls_reset()
    adapter.native_skill_controls_sampled.argtypes=[ctypes.c_uint32,ctypes.c_void_p]
    adapter.native_skill_feint_main.argtypes=[ctypes.c_void_p,ctypes.c_void_p,ctypes.c_uint32]
    adapter.native_skill_feint_main.restype=ctypes.c_uint32
    adapter.native_skill_copy_commands.argtypes=[ctypes.c_void_p,ctypes.c_void_p]
    adapter.native_skill_copy_commands.restype=ctypes.c_uint32
    return adapter


def record(kind,steps):
    return (struct.pack('<III',kind,1,len(steps))+b''.join(steps)).ljust(0x124,b'\0')


def table_bytes():
    # Native semi-auto angles relative to body: front, right, left, back.
    records=[record(kind,[stick(1,maximum=18,angle=angle,low=-width,high=width),
                         stick(0),pad(1<<9,8)])
             for kind,angle,width in [(2,0,30),(4,-90,60),(3,90,60),(5,180,30)]]
    records.append(record(26,HEEL_STEPS))
    return struct.pack('<I',len(records))+b''.join(records)


class HostSkill:
    def __init__(self,lib,port=0):
        self.lib,self.port=lib,port
        self.data,_,self.commands=admission_objects(lib,count=5)
        self.inp=ctypes.create_string_buffer(0x68)
        self.cursor=ctypes.create_string_buffer(0xa0)
        self.history=ctypes.create_string_buffer(0x800)
        self.accessor=ctypes.c_void_p(ctypes.addressof(self.history))
        struct.pack_into('<Q',self.inp,8,ctypes.addressof(self.accessor))
        struct.pack_into('<Q',self.inp,0x10,ctypes.addressof(self.commands))
        struct.pack_into('<Q',self.inp,0x18,ctypes.addressof(self.cursor))
        struct.pack_into('<I',self.inp,0x24,port*11)
        struct.pack_into('<I',self.inp,0x60,0x12345678)
        struct.pack_into('<i',self.cursor,0x10,port)
        ctypes.memmove(self.commands,table_bytes(),len(table_bytes()))
        self.calls=[]
        self.original=None
        self.callback=MAIN(self.receive)

    def use(self):
        ctypes.c_void_p.in_dll(self.lib,'native_skill_feint_original').value=ctypes.cast(
            self.callback,ctypes.c_void_p).value

    def receive(self,unit,inp,previous):
        payload=ctypes.string_at(inp,0x68)
        pointer=struct.unpack_from('<Q',payload,0x10)[0]
        count=ctypes.c_uint32.from_address(pointer).value
        data=ctypes.string_at(pointer,4+count*0x124)
        accessor=struct.unpack_from('<Q',payload,8)[0]
        history=ctypes.c_void_p.from_address(accessor).value
        self.calls.append((inp,data,history,payload))
        return self.original(data,history) if self.original else 0x5c

    def sampled(self,left=1,right=1,previous_right=0,head=1):
        struct.pack_into('<I',self.history,0x7d0,head)
        if head<100:
            struct.pack_into('<Iffff',self.history,head*20,0,0,left,0,right)
            struct.pack_into('<Iffff',self.history,((head+99)%100)*20,
                             0,0,left,0,previous_right)
        self.lib.native_skill_controls_sampled(self.port,self.history)

    def arm(self,previous=10,buttons=0,attack=1,defence=0,live=1):
        return self.lib.native_skill_controls_candidate(
            self.data,self.inp,previous,buttons,attack,defence,live)

    def main(self,previous=10):
        self.use()
        return self.lib.native_skill_feint_main(ctypes.addressof(self.data)+0x770,
                                               self.inp,previous)


def adapted_indices(data):
    return [i for i in range(struct.unpack_from('<I',data)[0])
            if data[4+i*0x124+12+28+4]==3]


def test_scoped_copy_preserves_native_objects_and_changes_only_four_ls_predicates(skill_adapter):
    h=HostSkill(skill_adapter)
    h.sampled();h.arm()
    before=h.inp.raw,h.commands.raw,h.history.raw,bytes(h.accessor)
    assert h.main()==0x5c
    inp,data,history,payload=h.calls[-1]
    assert inp!=ctypes.addressof(h.inp)
    assert adapted_indices(data)==[0,1,2,3]
    expected=bytearray(table_bytes())
    for i in range(4):expected[4+i*0x124+12+28+4]=3
    assert data==expected
    assert history==ctypes.addressof(h.history)
    assert payload[0x18:]==h.inp.raw[0x18:]
    assert before==(h.inp.raw,h.commands.raw,h.history.raw,bytes(h.accessor))


def test_fresh_rs_is_consumed_once_and_held_rs_does_not_repeat(skill_adapter):
    h=HostSkill(skill_adapter)
    h.sampled();h.arm();h.main();h.arm();h.main()
    assert adapted_indices(h.calls[0][1])==[0,1,2,3]
    assert not adapted_indices(h.calls[1][1])
    h.sampled(previous_right=1);h.arm();h.main()
    assert not adapted_indices(h.calls[-1][1])
    h.sampled(right=0,previous_right=1);h.arm();h.main()
    assert not adapted_indices(h.calls[-1][1])
    h.sampled();h.arm();h.main()
    assert adapted_indices(h.calls[-1][1])==[0,1,2,3]


def test_gradual_flick_arms_at_native_command_threshold_not_before(skill_adapter):
    h=HostSkill(skill_adapter)
    h.sampled(right=.75,previous_right=.6);h.arm();h.main()
    assert not adapted_indices(h.calls[-1][1])
    h.sampled(right=.85,previous_right=.75);h.arm();h.main()
    assert adapted_indices(h.calls[-1][1])==[0,1,2,3]


@pytest.mark.parametrize('case',['no_right','no_left','held_right','head_invalid',
    'no_sample','cpu','wrong_pad','defence','setplay','face_held','previous_kick',
    'reset','new_sample_not_armed'])
def test_adaptation_cannot_leak_into_non_gesture_or_non_local_context(skill_adapter,case):
    h=HostSkill(skill_adapter)
    if case!='no_sample':
        h.sampled(left=0 if case=='no_left' else 1,
            right=0 if case=='no_right' else 1,
            previous_right=1 if case=='held_right' else 0,
            head=100 if case=='head_invalid' else 1)
    if case=='cpu':h.cursor[0xd]=b'\1'
    if case=='wrong_pad':struct.pack_into('<i',h.cursor,0x10,1)
    h.arm(defence=case=='defence',live=case!='setplay',
          buttons=1 if case=='face_held' else 0,
          previous=3 if case=='previous_kick' else 10)
    if case=='reset':skill_adapter.native_skill_controls_reset()
    if case=='new_sample_not_armed':h.sampled()
    h.main()
    assert not adapted_indices(h.calls[-1][1])
    assert h.calls[-1][0]==ctypes.addressof(h.inp)


def test_two_pad_samples_are_owned_independently_and_rematch_clears_admission(skill_adapter):
    one,two=HostSkill(skill_adapter,0),HostSkill(skill_adapter,1)
    one.sampled(right=0);two.sampled()
    one.arm();two.arm();one.main();two.main()
    assert not adapted_indices(one.calls[-1][1])
    assert adapted_indices(two.calls[-1][1])==[0,1,2,3]
    assert two.calls[-1][2]==ctypes.addressof(two.history)
    skill_adapter.native_skill_controls_reset()
    two.main()
    assert not adapted_indices(two.calls[-1][1])


def test_cursor_becoming_cpu_after_list_admission_does_not_adapt(skill_adapter):
    h=HostSkill(skill_adapter)
    h.sampled();h.arm()
    h.cursor[0xd]=b'\1'
    h.main()
    assert not adapted_indices(h.calls[-1][1])


def test_reentrant_native_call_uses_original_objects_without_recursion(skill_adapter):
    h=HostSkill(skill_adapter)
    h.sampled();h.arm()
    def nested(data,history):
        if len(h.calls)==1:
            return skill_adapter.native_skill_feint_main(
                ctypes.addressof(h.data)+0x770,h.inp,10)
        return 0x77
    h.original=nested
    assert h.main()==0x77
    assert len(h.calls)==2
    assert adapted_indices(h.calls[0][1])==[0,1,2,3]
    assert not adapted_indices(h.calls[1][1])


@pytest.mark.parametrize('port',[0,1])
@pytest.mark.parametrize('ramp',[False,True])
@pytest.mark.parametrize('rs,expected,mirrored',[((0,-32767),2,0),((-32767,0),4,0),
                                      ((32767,0),4,1),((0,32767),5,0)])
def test_physical_held_ls_flick_reaches_real_native_main_once(
        native_image,physical_pipeline,skill_adapter,port,rs,expected,mirrored,ramp):
    o=PhysicalSkillOracle(native_image,physical_pipeline)
    h=HostSkill(skill_adapter,port)
    # Prepare genuine native global/support data once, with its default assist.
    o.main(SEMI_STEPS,[(0,0,0,0,0)]*30,kind=2)
    def execute(data,history):
        o.uc.mem_write(o.DATA,ctypes.string_at(history,0x800))
        o.uc.mem_write(o.DATA+0x5000,data)
        return o.run(0x66aa938,(o.DATA+0x3000,o.DATA+0x4000,10))
    h.original=execute
    def frame(rx=0,ry=0):
        o.sample(0,-32767,rx,ry,port=port)
        ctypes.memmove(h.history,bytes(o.uc.mem_read(o.sample_unit,0x800)),0x800)
        skill_adapter.native_skill_controls_sampled(port,h.history)
        h.arm()
        return h.main()
    for _ in range(30):assert frame()==0
    if ramp:assert frame(int(rs[0]*.75),int(rs[1]*.75))==0
    assert frame(*rs)==0x5c
    assert struct.unpack('<I',o.uc.mem_read(o.DATA+0x3038,4))[0]==expected
    # Native table ordering may select the mirrored side entry before the
    # opposite-side entry. Preserve that output flag, rather than inventing a
    # different skill kind or overriding native animation selection.
    assert o.uc.mem_read(o.DATA+0x303c,1)==bytes([mirrored])
    # Still steering and holding RS must not repeatedly apply the relaxation.
    assert frame(*rs)==0
    assert not adapted_indices(h.calls[-1][1])


def test_original_fresh_left_stick_gesture_is_not_replaced(skill_adapter):
    h=HostSkill(skill_adapter)
    # Original RS-first then LS edge occurs with RS already held. Keep that
    # table and dispatch untouched; native v130 oracle covers its recognition.
    h.sampled(left=0);h.arm();h.main()
    h.sampled(left=1,previous_right=1);h.arm();h.main()
    assert all(not adapted_indices(call[1]) for call in h.calls)


def test_sampling_and_reset_are_integrated_at_actual_native_boundaries():
    source=(ROOT/'source/native_pad_lab.inc').read_text(encoding='utf-8')
    sample=function(source,'native_lab_sample')
    assert sample.index('native_lab_sample_original(')<sample.index(
        '__atomic_store_n(&native_lab_input_units')<sample.index(
        'native_skill_controls_sampled(pad_no, unit)')
    reset=function(source,'native_pad_lab_reset')
    assert 'native_skill_controls_reset();' in reset


def test_native_input_extent_main_dispatch_and_accessor_contract(native_image):
    capstone=pytest.importorskip('capstone')
    cs=capstone.Cs(capstone.CS_ARCH_ARM64,capstone.CS_MODE_ARM)
    ctor=list(cs.disasm(native_image.read(0x66902fc,180),0x66902fc))
    assert any(i.mnemonic=='str' and i.op_str=='w9, [x0, #0x60]' for i in ctor)
    assert fnv(native_image.read(0x66902fc,180))==0x38af9897
    assert fnv(native_image.read(0x68135d0,64))==0xe7f3ea89
    base=list(cs.disasm(native_image.read(0x66903b0,176),0x66903b0))
    assert any(i.mnemonic=='ldr' and i.op_str=='x8, [x8, #0x48]' for i in base)


def test_real_base_exec_calls_main_slot_with_same_input_and_previous(native_image):
    o=SkillOracle(native_image)
    o.native(0x66903b0,176)
    unit,vt,inp=o.DATA,o.DATA+0x1000,o.DATA+0x2000
    o.uc.mem_write(unit,struct.pack('<Q',vt))
    o.uc.mem_write(unit+0x18,b'\1')
    o.uc.mem_write(vt+0x48,struct.pack('<Q',o.STOP+0x200))
    calls=[]
    def main():
        calls.append(tuple(o.uc.reg_read(o.reg.UC_ARM64_REG_X0+i) for i in range(3)))
        o.uc.reg_write(o.reg.UC_ARM64_REG_W0,0x5c)
        o.uc.reg_write(o.reg.UC_ARM64_REG_PC,o.uc.reg_read(o.reg.UC_ARM64_REG_LR))
    o.stubs[o.STOP+0x200]=main
    assert o.run(0x66903b0,(unit,inp,0,10))==0x5c
    assert calls==[(unit,inp,10)]
