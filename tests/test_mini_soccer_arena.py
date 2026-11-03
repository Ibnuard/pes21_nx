"""Project-authored court geometry, dimensions and UE import regression tests."""
import copy
import json
import math
import hashlib
import struct
from pathlib import Path
import sys

import pytest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from build_mini_soccer_arena import build_geometry,geometry_dimensions,write_source,seal_runtime_package,COLORS,OBJECT_PATH,GROUND_HALF_EXTENT_M,CAMERA_CLEAR_RADIUS_M,HORIZON_START_M,capsule_points,CITY_TEXTURE,CITY_RADIUS_M,CITY_HEIGHT_M,CITY_REPEATS,GROUND_UV_TILES_M,TEXTURE_SIZES,texture_png,terrain_noise
from stadium_import_bounds import validate_import_bounds
from audit_mini_soccer_arena import audit,audit_city_texture,audit_ground_textures,ground_uv_matches


@pytest.mark.parametrize('length,width',[(55.748298,48.168114),(42,30),(75,55)])
def test_arena_resizes_without_intruding_into_play_or_leaving_floor_holes(length,width):
    mesh=build_geometry(length,width)
    assert sum(len(face)-2 for face in mesh.faces)<25000
    hx,hy=length/2,width/2
    backing=next(c for c in mesh.components if c['name']=='continuous_backing')
    face=mesh.faces[backing['face_begin']]
    points=[mesh.vertices[i] for i in face]
    assert min(p[0] for p in points)<-hx and max(p[0] for p in points)>hx
    assert min(p[1] for p in points)<-hy and max(p[1] for p in points)>hy
    assert {p[2] for p in points}=={-.08}
    # Any authored geometry at/above turf is strictly outside the entire native
    # play rectangle, including benches, rails, underlays and large apron faces.
    for face in mesh.faces:
        points=[mesh.vertices[i] for i in face]
        if max(p[2] for p in points)<0:continue
        assert (min(p[0] for p in points)>hx or max(p[0] for p in points)<-hx or
                min(p[1] for p in points)>hy or max(p[1] for p in points)<-hy)
    assert len(mesh.faces)==len(mesh.materials)==len(mesh.uvs)
    for face,uv in zip(mesh.faces,mesh.uvs):
        assert len(face)==len(uv)
        p=[mesh.vertices[i] for i in face]
        a=[p[1][i]-p[0][i] for i in range(3)]
        b=[p[2][i]-p[0][i] for i in range(3)]
        cross=(a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0])
        assert sum(v*v for v in cross)>1e-12


def test_shared_dimension_defines_are_resolved_without_evaluating_code(tmp_path):
    dimensions=geometry_dimensions(ROOT/'source/mini_soccer_geometry.h')
    assert dimensions['length']==pytest.approx(105.12/math.sqrt(2)*.75)
    assert dimensions['width']==pytest.approx(68.12/math.sqrt(2))
    assert dimensions['goal_height']==2.44
    assert dimensions['apron']==4.5 and dimensions['fence_height']==3.2
    assert dimensions['gate_half_width']==2.0
    bad=tmp_path/'bad.h'
    bad.write_text('#define MINI_SOCCER_HALF_LENGTH_M __import__("os").getcwd()\n')
    with pytest.raises(ValueError):geometry_dimensions(bad)
    bad.write_text('#define MINI_SOCCER_HALF_LENGTH_M MINI_SOCCER_HALF_LENGTH_M\n')
    with pytest.raises(ValueError,match='recursive'):geometry_dimensions(bad)


@pytest.mark.parametrize('length,width,apron,height',[
    (float('nan'),48,4.5,3.2),(55,float('inf'),4.5,3.2),(0,48,4.5,3.2),
    (55,48,2,3.2),(55,48,4.5,10)])
def test_invalid_model_sizes_are_rejected(length,width,apron,height):
    with pytest.raises(ValueError):build_geometry(length,width,apron,height)


def test_authored_source_and_textures_are_deterministic_and_standalone(tmp_path):
    header=ROOT/'source/mini_soccer_geometry.h'
    dimensions=geometry_dimensions(header)
    mesh=build_geometry(dimensions['length'],dimensions['width'])
    a,b=tmp_path/'a',tmp_path/'b'
    for directory in (a,b):write_source(directory,dimensions,mesh,header)
    for path in a.rglob('*'):
        if path.is_file():assert path.read_bytes()==(b/path.relative_to(a)).read_bytes()
    source=json.loads((a/'arena.source.json').read_text())
    assert source['authored'] and not source['crowd'] and not source['collision']
    assert source['scenery_revision']==131
    assert source['native_pitch_retained']
    assert set(source['face_materials'])==set(COLORS)
    assert len(list((a/'textures').glob('*.png')))==len(COLORS)
    assert not list(a.rglob('*.uasset'))
    obj=(a/'MiniSoccerShell.obj').read_text()
    assert 'mtllib MiniSoccerShell.mtl' in obj
    assert (a/'textures/mini_city.png').read_bytes()==CITY_TEXTURE.read_bytes()
    city=source['environment']['city_texture']
    assert city['source_unchanged'] and city['sha256']==hashlib.sha256(CITY_TEXTURE.read_bytes()).hexdigest()


def test_compact_import_exception_keeps_units_axes_and_regular_stadium_guard():
    compact=dict(key='MiniSoccer',blender_bounds=[[-100,-85,-.08],[100,85,7.35]],
        authored_mini_arena=dict(schema=1,dimensions_m=dict(length=55.748298,width=48.168114),
                                crowd=False,collision=False,native_pitch_retained=True))
    extent=[10000,8500,371.5];origin=[0,0,363.5]
    validate_import_bounds(compact,extent,origin)
    for wrong_extent in ([100,85,3.715],[8500,10000,371.5],[10000,8500,float('nan')]):
        with pytest.raises(ValueError):validate_import_bounds(compact,wrong_extent,origin)
    changed=copy.deepcopy(compact);changed['key']='Anfield'
    with pytest.raises(ValueError):validate_import_bounds(changed,extent,origin)
    changed=copy.deepcopy(compact);changed.pop('authored_mini_arena')
    with pytest.raises(ValueError):validate_import_bounds(changed,extent,origin)
    regular=dict(key='Anfield',blender_bounds=[[-80,-60,-2],[80,60,30]])
    validate_import_bounds(regular,[8000,6000,1600],[0,0,1400])
    with pytest.raises(ValueError):validate_import_bounds(regular,[8000,6000,1600],[0,0,1410])


def test_runtime_metadata_binds_dimensions_and_verified_package_hash(tmp_path):
    header=ROOT/'source/mini_soccer_geometry.h'
    dimensions=geometry_dimensions(header)
    profile=tmp_path/'fbx.local.json'
    profile.write_text(json.dumps(dict(key='MiniSoccer',authored_mini_arena=dict(
        object_path=OBJECT_PATH,dimensions_m=dimensions))))
    package=tmp_path/'MiniSoccer.pak';package.write_bytes(b'authored test package')
    digest=hashlib.sha256(package.read_bytes()).hexdigest()
    package.with_suffix('.local.json').write_text(json.dumps(dict(sha256=digest,
        bytes=package.stat().st_size,roundtrip_members_verified=1,
        members=['PesMobile/Content/FootballNX/Stadiums/MiniSoccer/MiniSoccerShell.uasset'])))
    (tmp_path/'arena.source.json').write_text('authored geometry fixture')
    (tmp_path/'cooked-audit.json').write_text(json.dumps(dict(passed=True,
        all_material_position_sets_match=True,package_sha256=digest,dimensions_m=dimensions,
        source_sha256=hashlib.sha256((tmp_path/'arena.source.json').read_bytes()).hexdigest())))
    metadata=tmp_path/'runtime/MiniSoccer/arena.bin'
    seal_runtime_package(profile,package,metadata,header)
    magic,hx,hy,goal,height,apron,fence_height,gate,sha=struct.unpack('<8s7f32s',metadata.read_bytes())
    assert magic==b'NXMINI02' and sha.hex()==digest and len(metadata.read_bytes())==68
    assert [hx,hy,goal,height,apron,fence_height,gate]==pytest.approx(
        [dimensions['length']/2,dimensions['width']/2,dimensions['goal_width']/2,
         dimensions['goal_height'],dimensions['apron'],dimensions['fence_height'],
         dimensions['gate_half_width']],abs=2e-6)
    city_profile=json.loads(profile.read_text())
    city_profile['authored_mini_arena']['environment']={'city_texture':{'rgba':True}}
    profile.write_text(json.dumps(city_profile))
    with pytest.raises(ValueError,match='RGBA pixel audit'):
        seal_runtime_package(profile,package,metadata,header)
    city_audit=json.loads((tmp_path/'cooked-audit.json').read_text())
    city_audit['city_texture']={'source_rgba_pixels_preserved':True}
    (tmp_path/'cooked-audit.json').write_text(json.dumps(city_audit))
    with pytest.raises(ValueError,match='RGBA pixel audit'):
        seal_runtime_package(profile,package,metadata,header)
    city_audit['city_texture']['masked_material']=True
    (tmp_path/'cooked-audit.json').write_text(json.dumps(city_audit))
    seal_runtime_package(profile,package,metadata,header)
    city_profile['authored_mini_arena']['environment']={'ground_surface_revision':131}
    profile.write_text(json.dumps(city_profile))
    with pytest.raises(ValueError,match='ground UV and texture audits'):
        seal_runtime_package(profile,package,metadata,header)
    city_audit.update(ground_uvs={'passed':True},ground_textures={'passed':True})
    (tmp_path/'cooked-audit.json').write_text(json.dumps(city_audit))
    seal_runtime_package(profile,package,metadata,header)
    city_profile['authored_mini_arena']['environment']['ground_texture_sizes']={'M_mini_ground':1024}
    profile.write_text(json.dumps(city_profile))
    (tmp_path/'textures').mkdir();ground=tmp_path/'textures/mini_ground.png'
    ground.write_bytes(b'authored ground texture fixture')
    with pytest.raises(ValueError,match='current source texture'):
        seal_runtime_package(profile,package,metadata,header)
    city_audit['ground_textures']['textures']={'M_mini_ground':{
        'source_png_sha256':hashlib.sha256(ground.read_bytes()).hexdigest()}}
    (tmp_path/'cooked-audit.json').write_text(json.dumps(city_audit))
    seal_runtime_package(profile,package,metadata,header)
    ground.write_bytes(b'changed palette without recooking')
    with pytest.raises(ValueError,match='current source texture'):
        seal_runtime_package(profile,package,metadata,header)
    city_profile['authored_mini_arena'].pop('environment')
    profile.write_text(json.dumps(city_profile))
    package.write_bytes(b'wrong cooked package')
    with pytest.raises(ValueError,match='packing report'):
        seal_runtime_package(profile,package,metadata,header)
    dimensions['length']*=.9
    profile.write_text(json.dumps(dict(key='MiniSoccer',authored_mini_arena=dict(
        object_path=OBJECT_PATH,dimensions_m=dimensions))))
    with pytest.raises(ValueError,match='regenerate and recook'):
        seal_runtime_package(profile,package,metadata,header)


def test_cooked_audit_detects_stale_size_even_when_exterior_bounds_do_not_change(tmp_path):
    header=ROOT/'source/mini_soccer_geometry.h'
    dimensions=geometry_dimensions(header)
    mesh=build_geometry(dimensions['length'],dimensions['width'])
    write_source(tmp_path,dimensions,mesh,header)
    blob=bytearray();views=[];accessors=[];primitives=[]
    for index,material in enumerate(COLORS):
        points=[];indices=[];uvs=[]
        for face,used,coords in zip(mesh.faces,mesh.materials,mesh.uvs):
            if used!=material:continue
            start=len(points)
            points.extend((mesh.vertices[i][0],mesh.vertices[i][2],-mesh.vertices[i][1]) for i in face)
            uvs.extend((u,1-v) for u,v in coords)
            for i in range(1,len(face)-1):indices.extend((start,start+i,start+i+1))
        offset=len(blob)
        for point in points:blob.extend(struct.pack('<3f',*point))
        views.append(dict(buffer=0,byteOffset=offset,byteLength=len(blob)-offset))
        accessors.append(dict(bufferView=len(views)-1,componentType=5126,count=len(points),type='VEC3'))
        position=len(accessors)-1;offset=len(blob)
        for uv in uvs:blob.extend(struct.pack('<2f',*uv))
        views.append(dict(buffer=0,byteOffset=offset,byteLength=len(blob)-offset))
        accessors.append(dict(bufferView=len(views)-1,componentType=5126,count=len(uvs),type='VEC2'))
        uv_index=len(accessors)-1;offset=len(blob)
        blob.extend(struct.pack('<%dI'%len(indices),*indices))
        views.append(dict(buffer=0,byteOffset=offset,byteLength=len(blob)-offset))
        accessors.append(dict(bufferView=len(views)-1,componentType=5125,count=len(indices),type='SCALAR'))
        primitives.append(dict(material=index,attributes=dict(POSITION=position,TEXCOORD_0=uv_index),indices=len(accessors)-1))
    gltf=tmp_path/'cooked.gltf';binary=tmp_path/'cooked.bin'
    binary.write_bytes(blob)
    gltf.write_text(json.dumps(dict(buffers=[dict(uri=binary.name,byteLength=len(blob))],
        bufferViews=views,accessors=accessors,materials=[dict(name=n) for n in COLORS],
        meshes=[dict(primitives=primitives)])))
    result=audit(tmp_path/'arena.source.json',gltf)
    assert result['all_material_position_sets_match'] and result['materials']==len(COLORS)
    # Change the runoff geometry only: broad exterior 600x600m bounds remain.
    runoff=primitives[list(COLORS).index('M_mini_runoff')]['attributes']['POSITION']
    offset=views[accessors[runoff]['bufferView']]['byteOffset']
    original=struct.unpack_from('<f',blob,offset)[0]
    struct.pack_into('<f',blob,offset,original+.1)
    binary.write_bytes(blob)
    with pytest.raises(ValueError,match='Cooked arena differs'):
        audit(tmp_path/'arena.source.json',gltf)
    struct.pack_into('<f',blob,offset,original)
    ground_uv=primitives[list(COLORS).index('M_mini_ground')]['attributes']['TEXCOORD_0']
    offset=views[accessors[ground_uv]['bufferView']]['byteOffset']
    struct.pack_into('<f',blob,offset,0.)
    binary.write_bytes(blob)
    with pytest.raises(ValueError,match='ground UVs differ'):
        audit(tmp_path/'arena.source.json',gltf)


@pytest.mark.parametrize('length,width,gate',[(55.748298,48.168114,2),(42,30,1.5),(75,55,3)])
def test_fence_gate_matches_centered_physical_contract(length,width,gate):
    mesh=build_geometry(length,width,gate_half_width=gate)
    fy=width/2+4.5
    near=[]
    for face,material in zip(mesh.faces,mesh.materials):
        points=[mesh.vertices[i] for i in face]
        if material=='M_mini_net' and all(abs(p[1]+fy)<1e-8 for p in points):
            near.append((min(p[0] for p in points),max(p[0] for p in points)))
            assert {p[2] for p in points}=={.3,3.2}
    assert near
    assert max(b for a,b in near if b<0)==pytest.approx(-gate)
    assert min(a for a,b in near if a>0)==pytest.approx(gate)
    assert all(b<=-gate+1e-8 or a>=gate-1e-8 for a,b in near)
    posts=[c for c in mesh.components if c['name']=='fence_post']
    for x in (-gate,gate):
        assert any(all(abs(mesh.vertices[i][0]-x)<=.046 and abs(mesh.vertices[i][1]+fy)<=.046
                       for face in mesh.faces[c['face_begin']:c['face_end']] for i in face) for c in posts)


def test_open_venue_has_no_tall_camera_obstructions_and_continuous_ground():
    mesh=build_geometry(55.748298,48.168114)
    assert not any(any(token in c['name'] for token in ('tree','shrub','house','shelter','mast','bench'))
                   for c in mesh.components)
    fence_faces=set()
    for component in mesh.components:
        if component['name'].startswith('fence_'):
            fence_faces.update(range(component['face_begin'],component['face_end']))
    # Alpha net panels are deliberately retained, with their agreed ball fence.
    for index,(face,material) in enumerate(zip(mesh.faces,mesh.materials)):
        if index in fence_faces or material=='M_mini_net':continue
        points=[mesh.vertices[i] for i in face]
        if max(p[2] for p in points)>.10:
            assert min(math.hypot(p[0],p[1]) for p in points)>=HORIZON_START_M-1e-6
            assert min(math.hypot(p[0],p[1]) for p in points)>CAMERA_CLEAR_RADIUS_M
    backing=next(c for c in mesh.components if c['name']=='continuous_backing')
    points=[mesh.vertices[i] for i in mesh.faces[backing['face_begin']]]
    assert {p[0] for p in points}=={-GROUND_HALF_EXTENT_M,GROUND_HALF_EXTENT_M}
    assert {p[1] for p in points}=={-GROUND_HALF_EXTENT_M,GROUND_HALF_EXTENT_M}
    assert len([c for c in mesh.components if c['name']=='distant_landscape'])==4
    assert all(abs(v[0])<=GROUND_HALF_EXTENT_M and abs(v[1])<=GROUND_HALF_EXTENT_M for v in mesh.vertices)


def test_track_lanes_markings_direction_and_clearance_are_consistent():
    length,width=55.748298,48.168114
    mesh=build_geometry(length,width)
    names=[c['name'] for c in mesh.components]
    assert sum(n.startswith('running_lane_') for n in names)==4
    assert names.count('track_lane_line')==5
    assert names.count('running_direction')==8
    assert names.count('finish_line')==1
    fx,fy=length/2+4.5,width/2+4.5
    for c in mesh.components:
        if not c['name'].startswith(('running_lane_','track_','finish_line','running_direction')):continue
        for face in mesh.faces[c['face_begin']:c['face_end']]:
            points=[mesh.vertices[i] for i in face]
            assert all(abs(p[0])>fx+3 or abs(p[1])>fy+3 for p in points)
            # Every painted/paved surface faces upward, including both arrow directions.
            a,b,d=points[:3]
            assert (b[0]-a[0])*(d[1]-a[1])-(b[1]-a[1])*(d[0]-a[0])>0
    points=capsule_points(fx+4,fy+6)
    # Closed loop has a counterclockwise signed area and matching straight ends.
    area=sum(a[0]*b[1]-b[0]*a[1] for a,b in zip(points,points[1:]+points[:1]))
    assert area>0


@pytest.mark.parametrize('revision',[130,131])
def test_large_backing_guard_is_specific_and_still_checks_source_units(revision):
    profile=dict(key='MiniSoccer',blender_bounds=[[-300,-300,-.08],[300,300,14]],
        authored_mini_arena=dict(schema=1,dimensions_m=dict(length=55.748298,width=48.168114),
            crowd=False,collision=False,native_pitch_retained=True,scenery_revision=revision,
            environment=dict(ground_half_extent_m=300,camera_clear_radius_m=150,horizon_start_m=170,track_lanes=4)))
    validate_import_bounds(profile,[30000,30000,704],[0,0,696])
    for wrong in ([300,300,7.04],[30000,29000,704],[30000,30000,7040]):
        with pytest.raises(ValueError):validate_import_bounds(profile,wrong,[0,0,696])
    bad=copy.deepcopy(profile);bad['authored_mini_arena']['environment']['horizon_start_m']=100
    with pytest.raises(ValueError):validate_import_bounds(bad,[30000,30000,704],[0,0,696])
    bad=copy.deepcopy(profile);bad['authored_mini_arena'].pop('scenery_revision')
    with pytest.raises(ValueError):validate_import_bounds(bad,[30000,30000,704],[0,0,696])


def test_urban_panorama_surrounds_venue_preserves_aspect_and_joins_original_edges():
    mesh=build_geometry(55.748298,48.168114)
    panels=[c for c in mesh.components if c['name']=='distant_urban_panorama']
    assert len(panels)==CITY_REPEATS
    assert math.tau*CITY_RADIUS_M/CITY_REPEATS/CITY_HEIGHT_M==pytest.approx(3)
    for index,panel in enumerate(panels):
        for face,uv in zip(mesh.faces[panel['face_begin']:panel['face_end']],
                           mesh.uvs[panel['face_begin']:panel['face_end']]):
            points=[mesh.vertices[i] for i in face]
            assert all(math.hypot(p[0],p[1])==pytest.approx(CITY_RADIUS_M) for p in points)
            assert all(0<=v<=1 for point in uv for v in point)
            a,b,c=points[:3]
            normal=((b[1]-a[1])*(c[2]-a[2]),-(b[0]-a[0])*(c[2]-a[2]))
            assert normal[0]*a[0]+normal[1]*a[1]<0  # visible from the field
        # Mirroring pairs the same image edge across every join, including 360°.
        next_panel=panels[(index+1)%len(panels)]
        assert mesh.uvs[panel['face_end']-1][0][0]==mesh.uvs[next_panel['face_begin']][1][0]
    profile=dict(key='MiniSoccer',blender_bounds=[[-300,-300,-1],[300,300,CITY_HEIGHT_M-1]],
        authored_mini_arena=dict(schema=1,dimensions_m=dict(length=55.748298,width=48.168114),
            crowd=False,collision=False,native_pitch_retained=True,scenery_revision=131,
            environment=dict(ground_half_extent_m=300,camera_clear_radius_m=150,horizon_start_m=170,
                track_lanes=4,city_radius_m=190,city_height_m=CITY_HEIGHT_M,city_aspect=3,city_repeats=8)))
    validate_import_bounds(profile,[30000,30000,CITY_HEIGHT_M*50],[0,0,(CITY_HEIGHT_M-2)*50])
    profile['authored_mini_arena']['environment']['city_radius_m']=100
    with pytest.raises(ValueError,match='city contract'):
        validate_import_bounds(profile,[30000,30000,CITY_HEIGHT_M*50],[0,0,(CITY_HEIGHT_M-2)*50])


def test_cooked_city_audit_rejects_missing_alpha_or_changed_pixels(tmp_path):
    Image=pytest.importorskip('PIL.Image')
    original=tmp_path/'source.png';cooked=tmp_path/'decoded.png'
    sample=Image.new('RGBA',(12,4),(140,150,160,255))
    sample.putpixel((2,1),(180,190,200,0));sample.save(original);sample.save(cooked)
    digest=hashlib.sha256(original.read_bytes()).hexdigest()
    assert audit_city_texture(original,cooked,digest)['source_rgba_pixels_preserved']
    sample.convert('RGB').save(cooked)
    with pytest.raises(ValueError,match='alpha'):audit_city_texture(original,cooked,digest)
    sample.putpixel((2,1),(180,190,200,255));sample.save(cooked)
    with pytest.raises(ValueError,match='pixels differ'):audit_city_texture(original,cooked,digest)


def test_ground_mapping_retains_every_v130_vertex_and_uses_one_world_phase():
    dimensions=geometry_dimensions(ROOT/'source/mini_soccer_geometry.h')
    mesh=build_geometry(dimensions['length'],dimensions['width'])
    frozen={'vertices':mesh.vertices,'faces':mesh.faces,'face_materials':mesh.materials}
    # Accepted v130 geometry fingerprint: only texture coordinates may change.
    assert hashlib.sha256(json.dumps(frozen,separators=(',',':')).encode()).hexdigest()==\
        '116d6fa77bdec7ba2a2bad0c913a11044f5627350fd1e70c68dfe10d7baa69e0'
    for face,uvs,material in zip(mesh.faces,mesh.uvs,mesh.materials):
        if material not in GROUND_UV_TILES_M:continue
        repeat=GROUND_UV_TILES_M[material]
        for index,uv in zip(face,uvs):
            assert uv==pytest.approx((mesh.vertices[index][0]/repeat,mesh.vertices[index][1]/repeat))


def test_ground_texture_retains_variation_at_intro_scale_and_has_seamless_edges(tmp_path):
    import io
    Image=pytest.importorskip('PIL.Image');ImageStat=pytest.importorskip('PIL.ImageStat')
    for material,size in TEXTURE_SIZES.items():
        image=Image.open(io.BytesIO(texture_png(COLORS[material],False,material[7:])))
        assert image.size==(size,size) and image.getextrema()[3]==(255,255)
        if material=='M_mini_paving':continue
        assert max(ImageStat.Stat(image.convert('RGB').resize((32,32),Image.Resampling.BOX)).stddev)>\
            (4 if material=='M_mini_lawn' else 7)
        # Compare boundary texels, including small-scale blade/grit detail.
        assert list(image.crop((0,0,1,size)).getdata())==list(image.crop((size-1,0,size,size)).getdata())
        assert list(image.crop((0,0,size,1)).getdata())==list(image.crop((0,size-1,size,size)).getdata())
    assert terrain_noise(0,.37,7,41)==pytest.approx(terrain_noise(1,.37,7,41))


def test_ground_uv_audit_handles_half_precision_without_accepting_changed_scale():
    # Actual UE4.22 paving output, truncated to binary16 at an approximately 19x repeat.
    assert ground_uv_matches((18.953125,1.0),(18.96830177307129,.9999983417384328))
    assert ground_uv_matches((-.69482421875,-5.25),(-.695295254389445,-5.25))
    assert not ground_uv_matches((18.9375,1.0),(18.96830177307129,1.0))
    assert not ground_uv_matches((.695,1.0),(.3475,1.0))
    assert not ground_uv_matches((float('nan'),1.0),(.3475,1.0))


def test_ground_pixel_audit_detects_flat_or_old_textures(tmp_path):
    Image=pytest.importorskip('PIL.Image')
    source=tmp_path/'source';cooked=tmp_path/'cooked';source.mkdir();cooked.mkdir()
    path=source/'mini_ground.png';path.write_bytes(texture_png(COLORS['M_mini_ground'],False,'ground'))
    (cooked/'T_mini_ground.png').write_bytes(path.read_bytes())
    sizes={'M_mini_ground':1024}
    assert audit_ground_textures(source,cooked,sizes)['passed']
    Image.new('RGB',(1024,1024),(91,123,75)).save(cooked/'T_mini_ground.png')
    with pytest.raises(ValueError,match='variation'):audit_ground_textures(source,cooked,sizes)
    Image.new('RGB',(256,256),(91,123,75)).save(cooked/'T_mini_ground.png')
    with pytest.raises(ValueError,match='resolution'):audit_ground_textures(source,cooked,sizes)
