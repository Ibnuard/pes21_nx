"""Generate the project-authored, parametric Mini Soccer open-air arena.

The source scene uses metres, X along the pitch, Y across it, and Z up. Blender
exports the same FBX convention as the stadium pipeline (UE Y is inverted).
The native playable pitch/goals remain separate; this model owns the floor,
apron, fences, running track and the open landscape beyond the court.
No game assets are read or copied.
"""
from __future__ import annotations

import argparse
import ast
from functools import lru_cache
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
KEY = "MiniSoccer"
OBJECT_PATH = "/Game/FootballNX/Stadiums/MiniSoccer/MiniSoccerShell.MiniSoccerShell"
COLORS = {
    "M_mini_ground": (91, 123, 75),
    "M_mini_runoff": (44, 112, 92),
    "M_mini_paving": (174, 178, 167),
    "M_mini_blue": (24, 66, 91),
    "M_mini_metal": (50, 67, 73),
    "M_mini_light": (230, 238, 218),
    "M_mini_net": (117, 142, 147),
    "M_mini_track": (153, 75, 57),
    "M_mini_track_alt": (165, 83, 62),
    "M_mini_lawn": (106, 138, 83),
    "M_mini_horizon": (103, 133, 100),
    "M_mini_distant": (128, 153, 130),
    "M_mini_city": (173, 184, 181),
}
SMOOTH_MATERIALS = ("M_mini_ground", "M_mini_horizon", "M_mini_distant")
SCENERY_REVISION = 131
GROUND_HALF_EXTENT_M = 300.0
CAMERA_CLEAR_RADIUS_M = 150.0
HORIZON_START_M = 170.0
TRACK_LANE_WIDTH_M = 1.22
TRACK_LANES = 4
TEXTURE_SIZE = 256
GROUND_UV_TILES_M = {
    'M_mini_ground': 48.0, 'M_mini_lawn': 48.0,
    'M_mini_horizon': 48.0, 'M_mini_distant': 48.0, 'M_mini_paving': 4.0,
}
TEXTURE_SIZES = {
    'M_mini_ground': 1024, 'M_mini_lawn': 512, 'M_mini_horizon': 512,
    'M_mini_distant': 512, 'M_mini_paving': 512,
}
CITY_TEXTURE = ROOT / "art/mini_soccer/urban_panorama_v130.png"
CITY_RADIUS_M = 190.0
CITY_REPEATS = 8
CITY_ASPECT = 3.0
CITY_BOTTOM_M = -1.0
CITY_HEIGHT_M = math.tau * CITY_RADIUS_M / CITY_REPEATS / CITY_ASPECT


def geometry_dimensions(header: Path) -> dict[str, float]:
    """Read arithmetic-only geometry defines; never execute header text."""
    defines = dict(re.findall(r"^#define\s+(MINI_SOCCER_\w+)\s+([^\n]+)",
                              header.read_text(), re.M))
    visiting: set[str] = set()

    def resolve(name):
        if name in visiting or name not in defines:
            raise ValueError("Missing or recursive geometry define: " + name)
        visiting.add(name)
        expression = re.sub(r"(?<=\d)[fF]\b", "", defines[name].split("/*")[0]).strip()
        value = number(ast.parse(expression, mode="eval").body)
        visiting.remove(name)
        if not math.isfinite(value):
            raise ValueError("Nonfinite geometry define: " + name)
        return value

    def number(node):
        if isinstance(node, ast.Constant) and type(node.value) in (int, float):
            return float(node.value)
        if isinstance(node, ast.Name):
            return resolve(node.id)
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub)):
            return number(node.operand) * (-1 if isinstance(node.op, ast.USub) else 1)
        if isinstance(node, ast.BinOp) and isinstance(node.op, (ast.Add, ast.Sub, ast.Mult, ast.Div)):
            a, b = number(node.left), number(node.right)
            if isinstance(node.op, ast.Add): return a + b
            if isinstance(node.op, ast.Sub): return a - b
            if isinstance(node.op, ast.Mult): return a * b
            return a / b
        raise ValueError("Unsupported geometry expression")

    return dict(length=2 * resolve("MINI_SOCCER_HALF_LENGTH_M"),
                width=2 * resolve("MINI_SOCCER_HALF_WIDTH_M"),
                goal_width=2 * resolve("MINI_SOCCER_GOAL_HALF_WIDTH_M"),
                goal_height=resolve("MINI_SOCCER_GOAL_HEIGHT_M"),
                apron=resolve("MINI_SOCCER_FENCE_APRON_M"),
                fence_height=resolve("MINI_SOCCER_FENCE_HEIGHT_M"),
                gate_half_width=resolve("MINI_SOCCER_FENCE_GATE_HALF_WIDTH_M"))


class Mesh:
    def __init__(self):
        self.vertices = []
        self.faces = []
        self.uvs = []
        self.materials = []
        self.components = []

    def polygon(self, points, material, uv=None):
        start = len(self.vertices)
        self.vertices.extend(tuple(float(x) for x in p) for p in points)
        self.faces.append(tuple(start + i for i in range(len(points))))
        self.uvs.append(uv or ([(0, 0), (1, 0), (1, 1), (0, 1)] if len(points)==4 else
                             [(.5+.5*math.cos(i*2*math.pi/len(points)),
                               .5+.5*math.sin(i*2*math.pi/len(points))) for i in range(len(points))]))
        self.materials.append(material)

    def slab(self, label, x0, y0, x1, y1, z, material, repeat=1):
        begin = len(self.faces)
        self.polygon([(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)],
                     material, [(0, 0), ((x1-x0)/repeat, 0),
                                ((x1-x0)/repeat, (y1-y0)/repeat), (0, (y1-y0)/repeat)])
        self.components.append(dict(name=label, face_begin=begin, face_end=len(self.faces)))

    def box(self, label, center, size, material):
        begin = len(self.faces)
        x, y, z = center
        a, b, c = (s / 2 for s in size)
        vertices = [(x-a, y-b, z-c), (x+a, y-b, z-c), (x+a, y+b, z-c), (x-a, y+b, z-c),
                    (x-a, y-b, z+c), (x+a, y-b, z+c), (x+a, y+b, z+c), (x-a, y+b, z+c)]
        for face in ((0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4),
                     (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)):
            self.polygon([vertices[i] for i in face], material)
        self.components.append(dict(name=label, face_begin=begin, face_end=len(self.faces)))

    def ring(self, label, inner_x, inner_y, outer_x, outer_y, z, material):
        self.slab(label + "_left", -outer_x, -outer_y, -inner_x, outer_y, z, material)
        self.slab(label + "_right", inner_x, -outer_y, outer_x, outer_y, z, material)
        self.slab(label + "_near", -inner_x, -outer_y, inner_x, -inner_y, z, material)
        self.slab(label + "_far", -inner_x, inner_y, inner_x, outer_y, z, material)


def capsule_points(half_straight, radius, segments=64):
    """Counterclockwise oval, starting at the right end of the near straight."""
    return [(side*half_straight+radius*math.cos(angle),radius*math.sin(angle))
            for side,offset in ((1,-math.pi/2),(-1,math.pi/2))
            for angle in (offset+i*math.pi/segments for i in range(segments+1))]


def capsule_band(mesh, label, half_straight, inner, outer, z, material):
    begin=len(mesh.faces)
    a,b=capsule_points(half_straight,inner),capsule_points(half_straight,outer)
    for i in range(len(a)):
        j=(i+1)%len(a)
        points=[(*a[i],z),(*b[i],z),(*b[j],z),(*a[j],z)]
        mesh.polygon(points,material,[(p[0]/3,p[1]/3) for p in points])
    mesh.components.append(dict(name=label,face_begin=begin,face_end=len(mesh.faces)))


def track_number(mesh, number, x, y):
    """Simple authored seven-segment lane numbers painted flat on the track."""
    segments={1:'bc',2:'abdeg',3:'abcdg',4:'bcfg'}[number]
    strokes={'a':(0,.35,.55,.08),'b':(.24,.18,.08,.32),'c':(.24,-.18,.08,.32),
             'd':(0,-.35,.55,.08),'e':(-.24,-.18,.08,.32),'f':(-.24,.18,.08,.32),
             'g':(0,0,.55,.08)}
    for segment in segments:
        dx,dy,w,h=strokes[segment]
        mesh.slab('track_lane_number',x+dx-w/2,y+dy-h/2,x+dx+w/2,y+dy+h/2,.073,'M_mini_light')


def build_surroundings(mesh, fx, fy):
    """Flat athletics venue; distant terrain starts outside the camera envelope."""
    half_straight=fx+4.0
    radius=fy+6.0
    outer=radius+TRACK_LANES*TRACK_LANE_WIDTH_M
    # Everything near the court is paint or a flush surface: no huts, trees,
    # masts, benches, or other solid geometry for low/reverse cameras to hit.
    capsule_band(mesh,'infield_lawn_edge',half_straight,radius-2.2,radius,.040,'M_mini_lawn')
    capsule_band(mesh,'track_inner_edge',half_straight,radius-.13,radius,.062,'M_mini_light')
    for lane in range(TRACK_LANES):
        lo=radius+lane*TRACK_LANE_WIDTH_M
        capsule_band(mesh,'running_lane_'+str(lane+1),half_straight,lo,lo+TRACK_LANE_WIDTH_M,
                     .060,'M_mini_track' if lane%2==0 else 'M_mini_track_alt')
    for lane in range(TRACK_LANES+1):
        r=radius+lane*TRACK_LANE_WIDTH_M
        capsule_band(mesh,'track_lane_line',half_straight,r-.025,r+.025,.070,'M_mini_light')
    capsule_band(mesh,'track_outer_walk',half_straight,outer+.035,outer+2.5,.045,'M_mini_paving')
    capsule_band(mesh,'track_outer_lawn',half_straight,outer+2.5,outer+4.2,.040,'M_mini_lawn')
    # Gate access meets the infield edge. A separate approach resumes outside
    # the track, leaving all four running lanes continuous through the crossing.
    mesh.slab('gate_approach',-2,-radius,2,-fy-1,.048,'M_mini_paving',2)
    mesh.slab('venue_approach',-2.4,-outer-28,2.4,-outer-2.5,.046,'M_mini_paving',2)
    # Counterclockwise running: +X on the near straight, -X on the far straight.
    mesh.slab('finish_line',10-.055,-outer,10+.055,-radius,.074,'M_mini_light')
    for lane in range(TRACK_LANES):
        y=radius+(lane+.5)*TRACK_LANE_WIDTH_M
        track_number(mesh,lane+1,8.5,-y)
        for side in (-1,1):
            direction=-side;x=-12*side
            begin=len(mesh.faces)
            tip=(x+direction*.7,side*y,.075)
            upper=(x-direction*.40,side*y+.30,.075)
            notch=(x-direction*.1,side*y,.075)
            lower=(x-direction*.40,side*y-.30,.075)
            # Explicit triangles keep the inward notch out of FBX's polygon
            # triangulation and give both directions upward-facing markings.
            for triangle in ((tip,upper,notch),(tip,notch,lower)):
                mesh.polygon(list(triangle if direction>0 else reversed(triangle)), 'M_mini_light')
            mesh.components.append(dict(name='running_direction',face_begin=begin,face_end=len(mesh.faces)))
    # Broad, joined terrain bands replace the v129 low-poly props. They are
    # deliberately distant and shallow; the full opaque backing remains below.
    count=128
    rings=[]
    for radius_i,base,amplitude in ((HORIZON_START_M,.028,0),(195,1.6,.6),(225,10.2,3.4),
                                    (255,6.2,2.5),(290,.028,0)):
        rings.append([(radius_i*math.cos(i*2*math.pi/count),radius_i*math.sin(i*2*math.pi/count),
                       base+amplitude*(.6*math.sin(i*2*math.pi/count*3+.3)+
                                       .4*math.cos(i*2*math.pi/count*7))) for i in range(count)])
    for layer,(inner,outer_ring) in enumerate(zip(rings,rings[1:])):
        begin=len(mesh.faces)
        material='M_mini_horizon' if layer<2 else 'M_mini_distant'
        for i in range(count):
            j=(i+1)%count
            points=[inner[i],outer_ring[i],outer_ring[j],inner[j]]
            mesh.polygon(points,material,[(p[0]/12,p[1]/12) for p in points])
        mesh.components.append(dict(name='distant_landscape',face_begin=begin,face_end=len(mesh.faces)))
    # One original RGBA city panorama is repeated around the whole venue.
    # Alternate mirrored repeats meet at identical source edge texels: this
    # avoids vertical seams without repainting or stretching the source image.
    # Every panel is far beyond the clear camera envelope; no close props exist.
    segments=16
    for repeat in range(CITY_REPEATS):
        begin=len(mesh.faces)
        for segment in range(segments):
            t0=(repeat+segment/segments)*math.tau/CITY_REPEATS
            t1=(repeat+(segment+1)/segments)*math.tau/CITY_REPEATS
            a=(CITY_RADIUS_M*math.cos(t0),CITY_RADIUS_M*math.sin(t0))
            b=(CITY_RADIUS_M*math.cos(t1),CITY_RADIUS_M*math.sin(t1))
            u0,u1=segment/segments,(segment+1)/segments
            if repeat%2:u0,u1=1-u0,1-u1
            mesh.polygon([(*b,CITY_BOTTOM_M),(*a,CITY_BOTTOM_M),
                          (*a,CITY_BOTTOM_M+CITY_HEIGHT_M),(*b,CITY_BOTTOM_M+CITY_HEIGHT_M)],
                         'M_mini_city',[(u1,0),(u0,0),(u0,1),(u1,1)])
        mesh.components.append(dict(name='distant_urban_panorama',face_begin=begin,face_end=len(mesh.faces)))


def build_geometry(length, width, apron=None, fence_height=None, gate_half_width=None):
    defaults=geometry_dimensions(ROOT/"source/mini_soccer_geometry.h")
    apron=defaults['apron'] if apron is None else apron
    fence_height=defaults['fence_height'] if fence_height is None else fence_height
    gate_half_width=defaults['gate_half_width'] if gate_half_width is None else gate_half_width
    values = (length, width, apron, fence_height, gate_half_width)
    if not all(math.isfinite(v) for v in values):
        raise ValueError("Arena dimensions must be finite")
    if not (35 <= length <= 90 and 25 <= width <= 60 and 3.5 <= apron <= 8 and
            2 <= fence_height <= 5 and 1 <= gate_half_width <= 6):
        raise ValueError("Arena dimensions outside the supported Mini Soccer envelope")
    mesh = Mesh()
    hx, hy = length / 2, width / 2
    fx, fy = hx + apron, hy + apron
    # One continuous opaque backing covers the native floor and the former
    # stadium footprint. It costs two triangles, and never intersects play.
    mesh.slab("continuous_backing", -GROUND_HALF_EXTENT_M, -GROUND_HALF_EXTENT_M,
              GROUND_HALF_EXTENT_M, GROUND_HALF_EXTENT_M, -.08, "M_mini_ground", 4)
    # Native field is Z=0 to within 0.003 mm. These rings start 20 cm clear of
    # its touchlines. No apron polygon crosses the playing rectangle.
    mesh.ring("soft_runoff", hx+.20, hy+.20, hx+2.4, hy+2.4, .018, "M_mini_runoff")
    mesh.ring("court_apron", hx+2.4, hy+2.4, fx+1.0, fy+1.0, .022, "M_mini_paving")
    mesh.ring("exterior_ground", fx+1.0, fy+1.0, GROUND_HALF_EXTENT_M,
              GROUND_HALF_EXTENT_M, .028, "M_mini_ground")
    # Posts, low blue plinth and an alpha-tested authored wire net. A gap in
    # the near side provides access, with no door actor or collision wall.
    segments = [((-fx,-fy),(-gate_half_width,-fy)),
                ((gate_half_width,-fy),(fx,-fy)), ((-fx,fy),(fx,fy)),
                ((-fx,-fy),(-fx,fy)), ((fx,-fy),(fx,fy))]
    for edge, (p0,p1) in enumerate(segments):
        dx, dy = p1[0]-p0[0], p1[1]-p0[1]
        distance = math.hypot(dx,dy)
        count = math.ceil(distance / 4)
        for i in range(count+1):
            x, y = p0[0]+dx*i/count, p0[1]+dy*i/count
            mesh.box("fence_post", (x,y,fence_height/2), (.09,.09,fence_height), "M_mini_metal")
        for i in range(count):
            a = (p0[0]+dx*i/count, p0[1]+dy*i/count)
            b = (p0[0]+dx*(i+1)/count, p0[1]+dy*(i+1)/count)
            size = (abs(b[0]-a[0])+.09 if dx else .10,
                    abs(b[1]-a[1])+.09 if dy else .10, .30)
            mesh.box("fence_plinth", ((a[0]+b[0])/2,(a[1]+b[1])/2,.15), size, "M_mini_blue")
            repeat = distance/count/.50
            mesh.polygon([(a[0],a[1],.3), (b[0],b[1],.3),
                          (b[0],b[1],fence_height), (a[0],a[1],fence_height)],
                         "M_mini_net", [(0,0),(repeat,0),(repeat,(fence_height-.3)/.50),
                                        (0,(fence_height-.3)/.50)])
            top_size = (size[0],size[1],.07)
            mesh.box("fence_rail", ((a[0]+b[0])/2,(a[1]+b[1])/2,fence_height), top_size, "M_mini_metal")
    build_surroundings(mesh,fx,fy)
    # The v130 one-metre repeats collapsed to their average colour in intro
    # mip levels. Use one continuous world-space phase on every outer ground
    # face, including the distant terrain and the floor below the native turf.
    # Only UVs change: all accepted v130 vertices, faces and materials remain.
    for index,(face,material) in enumerate(zip(mesh.faces,mesh.materials)):
        repeat=GROUND_UV_TILES_M.get(material)
        if repeat is not None:
            mesh.uvs[index]=[(mesh.vertices[i][0]/repeat,mesh.vertices[i][1]/repeat) for i in face]
    return mesh


def texture_hash(x, y, seed):
    value=(x*0x1f123bb5 ^ y*0x5f356495 ^ seed*0x9e3779b9)&0xffffffff
    value^=value>>16;value=(value*0x7feb352d)&0xffffffff
    value^=value>>15;value=(value*0x846ca68b)&0xffffffff
    return ((value^(value>>16))&0xffff)/32767.5-1


@lru_cache(maxsize=48)
def noise_grid(cells, seed):
    return tuple(tuple(texture_hash(x,y,seed) for x in range(cells)) for y in range(cells))


def terrain_noise(u, v, cells, seed):
    """Periodic smooth value noise; opposite image edges have identical values."""
    x,y=u*cells,v*cells
    ix,iy=math.floor(x),math.floor(y)
    sx,sy=x-ix,y-iy
    sx=sx*sx*(3-2*sx);sy=sy*sy*(3-2*sy)
    grid=noise_grid(cells,seed)
    a=grid[iy%cells];b=grid[(iy+1)%cells]
    lo=a[ix%cells]*(1-sx)+a[(ix+1)%cells]*sx
    hi=b[ix%cells]*(1-sx)+b[(ix+1)%cells]*sx
    return lo*(1-sy)+hi*sy


def terrain_pixel(u, v, x, y, color, style):
    # Metre-scale wet/dry patches survive intro minification; smaller clumps,
    # blade flecks and soil grit add close detail without another texture fetch.
    wu=u+.035*terrain_noise(u,v,4,191)
    wv=v+.035*terrain_noise(u,v,4,193)
    macro=.58*terrain_noise(wu,wv,3,17)+.27*terrain_noise(wu,wv,7,41)+.15*terrain_noise(wu,wv,13,97)
    moisture=.72*terrain_noise(wu,wv,4,37)+.28*terrain_noise(wu,wv,11,59)
    clumps=.65*terrain_noise(wu,wv,29,23)+.35*terrain_noise(wu,wv,71,53)
    dry=max(0,min(.65,(moisture+.10)*1.15))
    soil=max(0,min(.45,(moisture+.24*clumps-.55)*2))
    green=(color[0]-8,color[1]-2,color[2]-10)
    straw=(119,139,81)
    earth=(138,125,90)
    if style=='lawn':dry*=.65;soil*=.35
    shade=14*macro+7*clumps+5*texture_hash(x,y,79)
    if texture_hash(x//2,y//4,83)>.83:shade+=7
    return tuple(max(0,min(255,round(((a*(1-dry)+b*dry)*(1-soil)+c*soil)+shade)))
                 for a,b,c in zip(green,straw,earth))


@lru_cache(maxsize=32)
def texture_png(color, wire=False, style=""):
    """Deterministic original texture bytes; cached for repeated source builds."""
    width = height = 64 if wire else TEXTURE_SIZES.get('M_mini_'+style,TEXTURE_SIZE)
    rows = []
    for y in range(height):
        row = bytearray()
        for x in range(width):
            alpha = 255 if not wire or x%16 < 1 or y%16 < 1 else 0
            rgb=None
            noise = 0 if wire else ((x*17+y*31+x*y)%13)-6
            if style in ("ground","lawn","horizon","distant"):
                rgb=terrain_pixel(x/(width-1),y/(height-1),x%(width-1),y%(height-1),color,style)
            elif style=="paving":
                px,py=x%(width-1),y%(height-1)
                noise=9*texture_hash(px//64,py//64,47)+4*texture_hash(px,py,71)
                if px%64<2 or py%64<2:noise-=28
            elif style.startswith("track"):
                noise=((x*29+y*17+x*y*3)%17)-8
            row.extend((*(rgb or [max(0,min(255,round(c+noise))) for c in color]),alpha))
        rows.append(b"\0"+row)
    def chunk(kind, payload):
        return struct.pack(">I",len(payload))+kind+payload+struct.pack(">I",zlib.crc32(kind+payload)&0xffffffff)
    return (b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">2I5B",width,height,8,6,0,0,0))+
            chunk(b"IDAT",zlib.compress(b"".join(rows),9))+chunk(b"IEND",b""))


def png(path, color, wire=False, style=""):
    path.write_bytes(texture_png(tuple(color),wire,style))


def write_source(output, dimensions, mesh, geometry_header):
    original_city=CITY_TEXTURE.read_bytes()
    if original_city[:8]!=b'\x89PNG\r\n\x1a\n':raise ValueError('City source must be a PNG')
    city_width,city_height,depth,color_type=struct.unpack('>IIBB',original_city[16:26])
    if depth!=8 or color_type!=6 or city_width/city_height!=CITY_ASPECT:
        raise ValueError('City source must retain 8-bit RGBA and its 3:1 panorama aspect')
    output.mkdir(parents=True, exist_ok=True)
    (output/"textures").mkdir(exist_ok=True)
    for material,color in COLORS.items():
        texture=output/"textures"/(material[2:]+".png")
        if material=='M_mini_city':
            shutil.copyfile(CITY_TEXTURE,texture)
        else:png(texture,color,material=="M_mini_net",material[7:])
    bounds = [[min(v[i] for v in mesh.vertices) for i in range(3)],
              [max(v[i] for v in mesh.vertices) for i in range(3)]]
    triangles = sum(len(f)-2 for f in mesh.faces)
    scene = dict(schema="FNX_MINI_ARENA_SOURCE_V1", key=KEY, dimensions_m=dimensions,
                 coordinate_system="metres; X length, Y width, Z up", vertices=mesh.vertices,
                 faces=mesh.faces, uvs=mesh.uvs, face_materials=mesh.materials,
                 components=mesh.components, bounds_m=bounds, triangle_count=triangles,
                 authored=True, scenery_revision=SCENERY_REVISION, crowd=False, collision=False,
                 environment=dict(ground_half_extent_m=GROUND_HALF_EXTENT_M,
                    camera_clear_radius_m=CAMERA_CLEAR_RADIUS_M,horizon_start_m=HORIZON_START_M,
                    track_lanes=TRACK_LANES,track_lane_width_m=TRACK_LANE_WIDTH_M,
                    city_radius_m=CITY_RADIUS_M,city_height_m=CITY_HEIGHT_M,
                    city_repeats=CITY_REPEATS,city_aspect=CITY_ASPECT,
                    ground_uv_tiles_m=GROUND_UV_TILES_M,ground_texture_sizes=TEXTURE_SIZES,
                    ground_surface_revision=131,
                    city_texture=dict(source=CITY_TEXTURE.relative_to(ROOT).as_posix(),
                        sha256=hashlib.sha256(original_city).hexdigest(),
                        width=city_width,height=city_height,rgba=True,source_unchanged=True)),
                 native_pitch_retained=True, geometry_header_sha256=hashlib.sha256(geometry_header.read_bytes()).hexdigest())
    (output/"arena.source.json").write_text(json.dumps(scene,separators=(",",":"))+"\n")
    # Editable interchange format available even when Blender is not installed.
    lines = ["# FootballNX project-authored Mini Soccer arena", "mtllib MiniSoccerShell.mtl"]
    lines.extend("v %.7f %.7f %.7f"%v for v in mesh.vertices)
    for uv in mesh.uvs: lines.extend("vt %.7f %.7f"%tuple(v) for v in uv)
    offset = 0
    for face, material in zip(mesh.faces,mesh.materials):
        lines.append("usemtl "+material)
        lines.append("f "+" ".join("%d/%d"%(index+1,offset+i+1) for i,index in enumerate(face)))
        offset += len(face)
    (output/"MiniSoccerShell.obj").write_text("\n".join(lines)+"\n")
    mtl = []
    for material,color in COLORS.items():
        mtl += ["newmtl "+material,"Kd "+" ".join("%.5f"%(c/255) for c in color),
                "map_Kd textures/"+material[2:]+".png"]
        if material in ('M_mini_net','M_mini_city'):
            mtl += ['map_d -imfchan a textures/'+material[2:]+'.png']
    (output/"MiniSoccerShell.mtl").write_text("\n".join(mtl)+"\n")
    return scene


def seal_runtime_package(profile_path, package_path, metadata_path, geometry_header):
    """Bind the actual cooked package to the dimensions in this source build."""
    profile=json.loads(profile_path.read_text())
    contract=profile.get('authored_mini_arena',{})
    if profile.get('key')!=KEY or contract.get('object_path')!=OBJECT_PATH:
        raise ValueError('Not the authored Mini Soccer package profile')
    actual=contract['dimensions_m']
    expected=geometry_dimensions(geometry_header)
    if any(not math.isfinite(actual[key]) or abs(actual[key]-value)>1e-5
           for key,value in expected.items()):
        raise ValueError('Arena source dimensions differ from the current native header; regenerate and recook')
    # Require the packer's verified round-trip report for this exact package,
    # not an arbitrary PAK supplied with a similarly named source profile.
    report_path=package_path.with_suffix('.local.json')
    report=json.loads(report_path.read_text())
    with package_path.open('rb') as stream:digest=hashlib.file_digest(stream,'sha256').digest()
    prefix='PesMobile/Content/FootballNX/Stadiums/MiniSoccer/'
    if (report.get('sha256')!=digest.hex() or report.get('bytes')!=package_path.stat().st_size or
            report.get('roundtrip_members_verified')!=len(report.get('members',[])) or
            not report.get('members') or any(not name.startswith(prefix) for name in report['members'])):
        raise ValueError('Package does not match its verified Mini Soccer packing report')
    audit=json.loads((profile_path.parent/'cooked-audit.json').read_text())
    source_path=profile_path.parent/'arena.source.json'
    if (audit.get('passed') is not True or audit.get('all_material_position_sets_match') is not True or
            audit.get('package_sha256')!=digest.hex() or
            audit.get('source_sha256')!=hashlib.sha256(source_path.read_bytes()).hexdigest() or
            any(abs(audit.get('dimensions_m',{}).get(key,-1)-value)>1e-5
                for key,value in expected.items())):
        raise ValueError('Cooked geometry audit does not match the source and packaged mesh')
    if contract.get('environment',{}).get('city_texture') and (
            audit.get('city_texture',{}).get('source_rgba_pixels_preserved') is not True or
            audit.get('city_texture',{}).get('masked_material') is not True):
        raise ValueError('Cooked city panorama needs the independent RGBA pixel audit before sealing')
    if contract.get('environment',{}).get('ground_surface_revision')==131 and (
            audit.get('ground_uvs',{}).get('passed') is not True or
            audit.get('ground_textures',{}).get('passed') is not True):
        raise ValueError('Cooked ground UV and texture audits are required before sealing')
    for material in contract.get('environment',{}).get('ground_texture_sizes',{}):
        path=profile_path.parent/'textures'/(material[2:]+'.png')
        proof=audit.get('ground_textures',{}).get('textures',{}).get(material,{})
        if proof.get('source_png_sha256')!=hashlib.sha256(path.read_bytes()).hexdigest():
            raise ValueError('Cooked ground audit does not match the current source texture: '+material)
    metadata_path.parent.mkdir(parents=True,exist_ok=True)
    metadata_path.write_bytes(struct.pack('<8s7f32s',b'NXMINI02',actual['length']/2,
        actual['width']/2,actual['goal_width']/2,actual['goal_height'],actual['apron'],
        actual['fence_height'],actual['gate_half_width'],digest))
    return dict(metadata=str(metadata_path),bytes=68,package=str(package_path),
                package_sha256=digest.hex(),dimensions_m=actual)


def blender_export(output, preview, preview_engine='cycles'):
    import bpy
    from mathutils import Vector
    source = json.loads((output/"arena.source.json").read_text())
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    geometry = bpy.data.meshes.new("MiniSoccerArena")
    geometry.from_pydata(source["vertices"],[],source["faces"])
    geometry.update()
    shell = bpy.data.objects.new("MiniSoccerShell",geometry)
    bpy.context.collection.objects.link(shell)
    bpy.context.view_layer.objects.active=shell
    shell.select_set(True)
    for name,color in COLORS.items():
        material = bpy.data.materials.new(name)
        material.diffuse_color=tuple(c/255 for c in color)+(1,)
        material.use_nodes=True
        nodes=material.node_tree.nodes
        tex=nodes.new("ShaderNodeTexImage")
        tex.image=bpy.data.images.load(str(output/"textures"/(name[2:]+".png")))
        shader=nodes.get("Principled BSDF")
        material.node_tree.links.new(tex.outputs["Color"],shader.inputs["Base Color"])
        shader.inputs["Roughness"].default_value=.85
        if name in ("M_mini_net","M_mini_city"):
            clip=nodes.new('ShaderNodeMath');clip.operation='GREATER_THAN'
            clip.inputs[1].default_value=.4
            material.node_tree.links.new(tex.outputs['Alpha'],clip.inputs[0])
            material.node_tree.links.new(clip.outputs[0],shader.inputs["Alpha"])
            material.surface_render_method="DITHERED"
        if name=='M_mini_city':
            # Preview the same cutout image as the unlit UE material, not a
            # flat Workbench colour or a billboard relit like a nearby wall.
            for link in list(shader.inputs['Base Color'].links):material.node_tree.links.remove(link)
            shader.inputs['Base Color'].default_value=(0,0,0,1)
            material.node_tree.links.new(tex.outputs['Color'],shader.inputs['Emission Color'])
            shader.inputs['Emission Strength'].default_value=.8
        geometry.materials.append(material)
    indices={name:i for i,name in enumerate(COLORS)}
    uv=geometry.uv_layers.new(name="UVMap")
    for polygon,coords,material in zip(geometry.polygons,source["uvs"],source["face_materials"]):
        polygon.material_index=indices[material]
        polygon.use_smooth=material in SMOOTH_MATERIALS
        for loop,point in zip(polygon.loop_indices,coords):uv.data[loop].uv=point
    # Source faces own independent UV corners. Weld identical positions only
    # after assigning those UVs so distant terrain normals can interpolate.
    # Hard surface polygons remain flat; no material, face or UV is removed.
    import bmesh
    bm=bmesh.new();bm.from_mesh(geometry)
    bmesh.ops.remove_doubles(bm,verts=list(bm.verts),dist=1e-7)
    bm.to_mesh(geometry);bm.free();geometry.update()
    bpy.context.scene.unit_settings.system="METRIC"
    bpy.context.scene.unit_settings.scale_length=1.0
    bpy.ops.export_scene.fbx(filepath=str(output/"MiniSoccerShell.fbx"),use_selection=True,
        object_types={"MESH"},global_scale=1.0,apply_unit_scale=True,
        apply_scale_options="FBX_SCALE_NONE",axis_forward="-Y",axis_up="Z",
        use_mesh_modifiers=True,bake_anim=False,path_mode="ABSOLUTE",add_leaf_bones=False)
    bpy.ops.export_scene.gltf(filepath=str(output/"MiniSoccerShell.glb"),use_selection=True,
                              export_format="GLB",export_yup=True)
    bpy.ops.wm.save_as_mainfile(filepath=str(output/"MiniSoccerShell.blend"))
    profile = dict(key=KEY,fbx=str(output/"MiniSoccerShell.fbx"),material_slots=list(COLORS),
        texture_files={name:str(output/"textures"/(name[2:]+".png")) for name in COLORS},
        textures={name[2:]:dict(max_texture_size=64 if name=="M_mini_net" else
                    (4096 if name=='M_mini_city' else TEXTURE_SIZES.get(name,TEXTURE_SIZE)),
                  alpha_range=[0,255] if name in ("M_mini_net","M_mini_city") else [255,255]) for name in COLORS},
        material_policies={name:dict(two_sided=name=="M_mini_net",
            masked=name in ("M_mini_net","M_mini_city")) for name in COLORS},
        blender_bounds=source["bounds_m"],close_camera_cutaway=False,
        shell_triangles=dict(original=source["triangle_count"],reduced=source["triangle_count"]),
        authored_mini_arena=dict(schema=1,dimensions_m=source["dimensions_m"],crowd=False,
            scenery_revision=SCENERY_REVISION,environment=source['environment'],
            collision=False,native_pitch_retained=True,object_path=OBJECT_PATH))
    (output/"fbx.local.json").write_text(json.dumps(profile,indent=2)+"\n")
    if preview:
        if preview_engine=='workbench':
            raise ValueError('Urban skyline previews require --preview-engine cycles to evaluate the original RGBA texture')
        # Reference field and goals are for an offline composition preview.
        # They are never exported or saved into the actual arena source mesh.
        if preview_engine=='workbench':
            # Workbench does not evaluate image alpha. Show a coarse geometric
            # wire grid in the preview only, never in the exported/cooked mesh.
            import bmesh
            bm=bmesh.new();bm.from_mesh(geometry)
            bmesh.ops.delete(bm,geom=[f for f in bm.faces if f.material_index==indices['M_mini_net']],context='FACES')
            bm.to_mesh(geometry);bm.free()
            wire=Mesh()
            for face,material in zip(source['faces'],source['face_materials']):
                if material!='M_mini_net':continue
                a,b,c,_=[source['vertices'][i] for i in face]
                distance=math.hypot(b[0]-a[0],b[1]-a[1]);height=c[2]-a[2]
                count=math.ceil(distance/.5)
                for i in range(1,count):
                    x=a[0]+(b[0]-a[0])*i/count;y=a[1]+(b[1]-a[1])*i/count
                    wire.box('PreviewWire',(x,y,a[2]+height/2),(.015,.015,height),'M_mini_net')
                for i in range(1,math.ceil(height/.5)):
                    wire.box('PreviewWire',((a[0]+b[0])/2,(a[1]+b[1])/2,a[2]+i*.5),
                        (abs(b[0]-a[0])+.015,abs(b[1]-a[1])+.015,.015),'M_mini_net')
            wire_mesh=bpy.data.meshes.new('PreviewFenceGrid');wire_mesh.from_pydata(wire.vertices,[],wire.faces)
            wire_obj=bpy.data.objects.new('PreviewFenceGrid',wire_mesh);bpy.context.collection.objects.link(wire_obj)
            wire_mesh.materials.append(geometry.materials[indices['M_mini_net']])
        def box(name, location, scale, color):
            bpy.ops.mesh.primitive_cube_add(size=1,location=location)
            obj=bpy.context.object;obj.name=name;obj.scale=scale
            mat=bpy.data.materials.get(name) or bpy.data.materials.new(name)
            mat.diffuse_color=color;obj.data.materials.append(mat)
            return obj
        d=source["dimensions_m"];hx,hy=d["length"]/2,d["width"]/2
        for i in range(10):
            box("ReferenceGrass"+str(i),(0,-hy+(i+.5)*d["width"]/10,0),
                (d["length"],d["width"]/10,.01),(.055+.01*(i%2),.20+.025*(i%2),.10,1))
        for x,y,sx,sy in ((-hx,0,.10,d["width"]),(hx,0,.10,d["width"]),
                           (0,-hy,d["length"],.10),(0,hy,d["length"],.10),(0,0,.10,d["width"])):
            box("ReferenceWhite",(x,y,.025),(sx,sy,.012),(.8,.85,.8,1))
        for side in (-1,1):
            for lateral in (-1,1):
                box("ReferenceGoal",(side*hx,lateral*d["goal_width"]/2,d["goal_height"]/2),
                    (.08,.08,d["goal_height"]),(.82,.85,.83,1))
            box("ReferenceCrossbar",(side*hx,0,d["goal_height"]),(.08,d["goal_width"],.08),(.82,.85,.83,1))
        bpy.ops.object.camera_add(location=(hx*3.7,-hy*4.1,95))
        camera=bpy.context.object;camera.rotation_euler=(Vector((0,0,0))-camera.location).to_track_quat("-Z","Y").to_euler()
        camera.data.type="ORTHO";camera.data.ortho_scale=max(d["length"]*3.4,d["width"]*4)
        scene=bpy.context.scene;scene.camera=camera
        if preview_engine=='workbench':
            scene.render.engine='BLENDER_WORKBENCH'
            scene.display.shading.light='STUDIO';scene.display.shading.color_type='MATERIAL'
            scene.display.shading.show_shadows=True;scene.display.shading.show_cavity=True
            scene.display.shading.cavity_type='BOTH';scene.display.shading.show_specular_highlight=False
            scene.display.shading.background_type='WORLD'
        else:
            scene.render.engine="CYCLES";scene.cycles.samples=12;scene.cycles.use_denoising=True
        scene.render.resolution_x=1280;scene.render.resolution_y=900;scene.render.resolution_percentage=100
        scene.world.use_nodes=True;scene.world.node_tree.nodes["Background"].inputs[0].default_value=(.63,.72,.82,1)
        scene.world.color=(.42,.57,.70)
        scene.world.node_tree.nodes["Background"].inputs[1].default_value=.5
        bpy.ops.object.light_add(type="SUN",location=(0,0,50));bpy.context.object.rotation_euler=(.35,-.4,-.5)
        bpy.context.object.data.energy=2
        scene.view_settings.view_transform="Standard"
        scene.render.image_settings.file_format="PNG";scene.render.filepath=str(output/"MiniSoccer-preview.png")
        bpy.ops.render.render(write_still=True)
        # Ground-level checks expose scenery gaps hidden by an overhead image.
        camera.data.type='PERSP';camera.data.lens=26
        scene.render.resolution_y=720
        for name,location,target in (
                ('corner',(hx-2,-hy-2,1.65),(-hx*.55,hy*.55,2.4)),
                ('goal',(-hx+1,0,.75),(hx+20,0,2.2)),
                ('entrance',(0,-hy-d['apron']-26,2.2),(0,hy+14,3.2)),
                ('reverse-goal',(hx+15,0,5),(0,0,.7)),
                ('replay',(hx+38,-hy-21,17),(0,0,1.3)),
                ('reverse-replay',(-hx-38,hy+21,17),(0,0,1.3))):
            camera.location=location
            camera.rotation_euler=(Vector(target)-camera.location).to_track_quat('-Z','Y').to_euler()
            scene.render.filepath=str(output/('MiniSoccer-preview-'+name+'.png'))
            bpy.ops.render.render(write_still=True)
    print("FNX_MINI_ARENA_EXPORT_OK",source["triangle_count"],len(COLORS))


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--geometry-header",type=Path,default=ROOT/"source/mini_soccer_geometry.h")
    parser.add_argument("--length",type=float)
    parser.add_argument("--width",type=float)
    parser.add_argument("--apron",type=float)
    parser.add_argument("--fence-height",type=float)
    parser.add_argument("--gate-half-width",type=float)
    parser.add_argument("--blender",type=Path)
    parser.add_argument("--preview",action="store_true")
    parser.add_argument("--preview-engine",choices=['workbench','cycles'],default='cycles')
    parser.add_argument("--seal-package",type=Path,
                        help="After cooking, seal the verified PAK and source dimensions for runtime")
    parser.add_argument("--runtime-metadata",type=Path,
                        help="Destination for the 68-byte MiniSoccer/arena.bin runtime contract")
    parser.add_argument("--blender-stage",action="store_true",help=argparse.SUPPRESS)
    args=parser.parse_args(argv)
    output=args.output.resolve()
    if args.blender_stage:
        blender_export(output,args.preview,args.preview_engine)
        return
    if args.seal_package:
        if not args.runtime_metadata:parser.error('--seal-package needs --runtime-metadata')
        print(json.dumps(seal_runtime_package(output/'fbx.local.json',args.seal_package,
            args.runtime_metadata,args.geometry_header),indent=2))
        return
    dimensions=geometry_dimensions(args.geometry_header)
    if args.length is not None:dimensions["length"]=args.length
    if args.width is not None:dimensions["width"]=args.width
    for key in ('apron','fence_height','gate_half_width'):
        value=getattr(args,key)
        if value is not None:dimensions[key]=value
    mesh=build_geometry(dimensions["length"],dimensions["width"],dimensions['apron'],
                        dimensions['fence_height'],dimensions['gate_half_width'])
    scene=write_source(output,dimensions,mesh,args.geometry_header)
    if args.blender:
        command=[str(args.blender),"--background","--factory-startup","--threads","1",
                 "--python",str(Path(__file__).resolve()),"--","--output",str(output),"--blender-stage"]
        if args.preview:command+=['--preview','--preview-engine',args.preview_engine]
        subprocess.run(command,check=True)
    print(json.dumps(dict(output=str(output),dimensions_m=dimensions,triangles=scene["triangle_count"],
                          object_path=OBJECT_PATH),indent=2))


if __name__ == "__main__":
    main(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else None)
