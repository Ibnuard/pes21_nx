"""Independently compare exported cooked Mini Soccer geometry to authored source.

Export the cooked mesh using locally supplied UModel with -gltf -game=ue4.22.
The check covers every material's complete position set and triangle count,
so a stale differently sized cooked shell cannot pass on broad bounds alone.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess


def audit_city_texture(original_path, cooked_path, expected_sha256):
    """Check decoded pixels from the actual PAK, including transparent sky."""
    from PIL import Image
    if hashlib.sha256(original_path.read_bytes()).hexdigest()!=expected_sha256:
        raise ValueError('City source texture differs from the authored source manifest')
    with Image.open(original_path) as original, Image.open(cooked_path) as cooked:
        if original.mode!='RGBA' or cooked.mode!='RGBA' or original.size!=cooked.size:
            raise ValueError('Cooked city panorama lost source dimensions or alpha')
        pixels=original.tobytes()
        if pixels!=cooked.tobytes():
            raise ValueError('Cooked city panorama pixels differ from the original RGBA source')
        if original.getextrema()[3]!=(0,255):
            raise ValueError('City panorama does not retain transparent sky and opaque ground')
        return dict(passed=True,width=original.width,height=original.height,
            source_rgba_pixels_preserved=True,alpha_range=[0,255],
            decoded_rgba_sha256=hashlib.sha256(pixels).hexdigest())


def audit_ground_textures(source_folder, cooked_folder, sizes):
    """Verify cooked ETC1 ground retains texture scale and distant variation."""
    from PIL import Image, ImageChops, ImageStat
    result={}
    for material,size in sizes.items():
        with Image.open(source_folder/(material[2:]+'.png')) as source, \
                Image.open(cooked_folder/('T_'+material[2:]+'.png')) as cooked:
            if source.size!=(size,size) or cooked.size!=source.size:
                raise ValueError('Cooked ground texture has a stale resolution: '+material)
            original=source.convert('RGB');actual=cooked.convert('RGB')
            error=max(ImageStat.Stat(ImageChops.difference(original,actual)).mean)
            coarse=actual.resize((32,32),Image.Resampling.BOX)
            variation=max(ImageStat.Stat(coarse).stddev)
            # ETC1 is lossy: compare decoded pixels within a conservative mean
            # error, and verify detail survives minification instead of flat colour.
            minimum=2 if material=='M_mini_paving' else (4 if material=='M_mini_lawn' else 7)
            if error>10 or variation<minimum:
                raise ValueError('Cooked ground texture lost its authored variation: '+material)
            result[material]=dict(size=size,maximum_channel_mae=error,
                distant_contrast_stddev=variation,
                source_png_sha256=hashlib.sha256((source_folder/(material[2:]+'.png')).read_bytes()).hexdigest())
    return dict(passed=True,textures=result)


def accessor(document, blob, index):
    row=document['accessors'][index]
    view=document['bufferViews'][row['bufferView']]
    kinds={5126:'f',5125:'I',5123:'H',5121:'B'}
    count={'SCALAR':1,'VEC2':2,'VEC3':3,'VEC4':4}[row['type']]
    layout=struct.Struct('<'+kinds[row['componentType']]*count)
    offset=view.get('byteOffset',0)+row.get('byteOffset',0)
    stride=view.get('byteStride',layout.size)
    if (row.get('sparse') or view.get('buffer',0)!=0 or stride<layout.size or offset<0 or
            offset+max(0,row['count']-1)*stride+layout.size>len(blob)):
        raise ValueError('Invalid cooked geometry accessor')
    return [layout.unpack_from(blob,offset+i*stride) for i in range(row['count'])]


def ground_uv_matches(actual, expected):
    """Allow one binary16 step, including UE's V flip and truncating conversion."""
    if not all(math.isfinite(value) for value in (*actual,*expected)):return False
    for axis,(value,target) in enumerate(zip(actual,expected)):
        # UModel may invert V after the engine quantized its original value.
        magnitude=max(abs(target),abs(1-target) if axis else 0,2**-14)
        step=2**(math.floor(math.log2(magnitude))-10)
        if abs(value-target)>step+1e-4:return False
    return True


def audit(source_path, gltf_path):
    source=json.loads(source_path.read_text())
    document=json.loads(gltf_path.read_text())
    if len(document['buffers'])!=1:raise ValueError('Expected one cooked mesh buffer')
    uri=Path(document['buffers'][0]['uri'])
    if uri.name!=str(uri):raise ValueError('Unsafe exported buffer reference')
    blob=(gltf_path.parent/uri).read_bytes()
    def position_tuple(position):
        if not all(math.isfinite(v) for v in position):raise ValueError('Nonfinite vertex')
        return tuple(position)
    def unmatched(left,right):
        # A rounded-cell equality would reject a valid float32 position that
        # lands on the opposite side of an exact half-millimetre boundary.
        buckets={}
        for p in right:
            buckets.setdefault(tuple(math.floor(v*1000) for v in p),[]).append(p)
        missing=0
        for p in left:
            cell=tuple(math.floor(v*1000) for v in p)
            candidates=(q for x in (-1,0,1) for y in (-1,0,1) for z in (-1,0,1)
                        for q in buckets.get((cell[0]+x,cell[1]+y,cell[2]+z),[]))
            if not any(max(abs(a-b) for a,b in zip(p,q))<=.001 for q in candidates):missing+=1
        return missing
    expected={}
    for face,material in zip(source['faces'],source['face_materials']):
        section=expected.setdefault(material,dict(points=set(),triangles=0))
        section['triangles']+=len(face)-2
        for index in face:
            x,y,z=source['vertices'][index]
            # UModel static glTF is (UE X,Z,Y), in metres; FBX inverted source Y.
            section['points'].add(position_tuple((x,z,-y)))
    actual={}
    ground_tiles=source.get('environment',{}).get('ground_uv_tiles_m',{})
    checked_ground=set()
    for mesh in document['meshes']:
        for primitive in mesh['primitives']:
            if primitive.get('mode',4)!=4:raise ValueError('Non-triangle cooked primitive')
            material=document['materials'][primitive['material']]['name']
            if material in actual:raise ValueError('Duplicate cooked material section')
            points=accessor(document,blob,primitive['attributes']['POSITION'])
            if material in ground_tiles:
                if 'TEXCOORD_0' not in primitive['attributes']:
                    raise ValueError('Cooked ground UVs are missing: '+material)
                uvs=accessor(document,blob,primitive['attributes']['TEXCOORD_0'])
                repeat=ground_tiles[material]
                # UModel glTF is (X,Z,-Y); texture V is inverted by UE import.
                if len(uvs)!=len(points) or any(not ground_uv_matches(uv,
                        (p[0]/repeat,1+p[2]/repeat)) for p,uv in zip(points,uvs)):
                    raise ValueError('Cooked ground UVs differ from the world-space texture contract: '+material)
                checked_ground.add(material)
            indices=accessor(document,blob,primitive['indices'])
            if len(indices)%3 or any(i[0]>=len(points) for i in indices):
                raise ValueError('Invalid cooked triangle indices')
            actual[material]=dict(points={position_tuple(p) for p in points},triangles=len(indices)//3)
    differences={}
    for name in set(actual)|set(expected):
        a=actual.get(name,dict(points=set(),triangles=-1))
        e=expected.get(name,dict(points=set(),triangles=-1))
        missing=unmatched(e['points'],a['points']);extra=unmatched(a['points'],e['points'])
        if missing or extra or a['triangles']!=e['triangles']:
            differences[name]=dict(expected_triangles=e['triangles'],cooked_triangles=a['triangles'],
                                   missing_vertices=missing,unexpected_vertices=extra)
    if differences:
        raise ValueError('Cooked arena differs from source: '+str(differences))
    if checked_ground!=set(ground_tiles):raise ValueError('Cooked ground material is missing')
    return dict(passed=True,materials=len(actual),triangles=sum(s['triangles'] for s in actual.values()),
                position_tolerance_mm=1,all_material_position_sets_match=True,
                ground_uvs=dict(passed=True,materials=len(checked_ground),
                                tolerance='one binary16 step plus 0.0001; V flip accounted for'),
                source_sha256=hashlib.sha256(source_path.read_bytes()).hexdigest(),
                exported_gltf_sha256=hashlib.sha256(gltf_path.read_bytes()).hexdigest(),
                dimensions_m=source['dimensions_m'],hardware_tested=False)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source',type=Path,required=True)
    parser.add_argument('--package',type=Path,required=True)
    parser.add_argument('--repak',type=Path,required=True)
    parser.add_argument('--umodel',type=Path,required=True)
    parser.add_argument('--work',type=Path,required=True,help='Fresh audit directory')
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    args.work.mkdir(parents=True,exist_ok=False)
    unpacked=args.work/'unpacked'
    exported=args.work/'exported'
    subprocess.run([str(args.repak),'unpack','-q','-o',str(unpacked),str(args.package)],check=True)
    command=[str(args.umodel),'-export','-gltf','-png','-game=ue4.22',
             '-path='+str(unpacked/'PesMobile/Content'),'-out='+str(exported),'MiniSoccerShell']
    result=subprocess.run(command,capture_output=True,check=True)
    (args.work/'umodel.log').write_bytes(result.stdout+result.stderr)
    if b'ERROR:' in result.stdout+result.stderr:raise ValueError('Cooked mesh export failed')
    gltf=exported/'FootballNX/Stadiums/MiniSoccer/MiniSoccerShell.gltf'
    result=audit(args.source,gltf)
    environment=json.loads(args.source.read_text()).get('environment',{})
    if environment.get('ground_texture_sizes'):
        result['ground_textures']=audit_ground_textures(args.source.parent/'textures',gltf.parent,
                                                       environment['ground_texture_sizes'])
    city=environment.get('city_texture')
    if city:
        result['city_texture']=audit_city_texture(args.source.parent/'textures/mini_city.png',
            gltf.parent/'T_mini_city.png',city['sha256'])
        material=(gltf.parent/'M_mini_city.props.txt').read_text()
        if 'BlendMode = BLEND_Masked (1)' not in material or 'OpacityMaskClipValue = 0.4' not in material:
            raise ValueError('Cooked city material lost its masked skyline alpha policy')
        result['city_texture'].update(masked_material=True,opacity_clip=.4)
    with args.package.open('rb') as stream:result['package_sha256']=hashlib.file_digest(stream,'sha256').hexdigest()
    args.output.parent.mkdir(parents=True,exist_ok=True)
    args.output.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,indent=2))


if __name__=='__main__':main()
