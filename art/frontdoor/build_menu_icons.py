"""Build all FootballNX menu pictograms from the same 32-unit silhouettes."""
from io import BytesIO
import json
from math import cos, pi, sin
from pathlib import Path

from PIL import Image, ImageDraw, ImageOps


ROOT = Path(__file__).resolve().parents[2]
SCALE = 10
CELL = 96
NAVY = (9, 17, 37)
WHITE = (255, 255, 255)


class Icon:
    def __init__(self):
        self.mask = Image.new("L", (32 * SCALE, 32 * SCALE))
        self.draw = ImageDraw.Draw(self.mask)

    @staticmethod
    def coords(values):
        return tuple(round(x * SCALE) for x in values)

    def box(self, box, radius=0, fill=255):
        self.draw.rounded_rectangle(self.coords(box), radius * SCALE, fill=fill)

    def oval(self, box, fill=255):
        self.draw.ellipse(self.coords(box), fill=fill)

    def shape(self, *points, fill=255):
        self.draw.polygon([self.coords(p) for p in points], fill=fill)

    def line(self, *points, width=2, fill=255):
        self.draw.line([self.coords(p) for p in points], fill=fill, width=round(width*SCALE), joint="curve")


def radial(cx, cy, radius, angle):
    return cx + radius*cos(angle), cy + radius*sin(angle)


def symbol(name):
    a = Icon()
    box, oval, shape, line = a.box, a.oval, a.shape, a.line
    if name == "ball":
        oval((2,2,30,30))
        oval((4.6,4.6,27.4,27.4),0)
        angles = [-pi/2 + i*2*pi/5 for i in range(5)]
        for angle in angles:
            line(radial(16,16,5,angle),radial(16,16,12.7,angle),width=1.3)
            shape(*(radial(16,16,r,angle+d) for r,d in ((13.2,-.32),(10.3,-.32),(8.7,0),(10.3,.32),(13.2,.32))))
        shape(*(radial(16,16,5.8,t) for t in angles))
    elif name == "clapperboard":
        box((3,13,29,28),2)
        shape((3,11.6),(2,6.2),(27.7,1.7),(28.8,7.1))
        for x,y in ((9,5.1),(18,3.5)):
            line((x,y),(x+3,y+4.3),width=1.5,fill=0)
        shape((13,16),(13,25),(21.5,20.5),fill=0)
    elif name == "trophy":
        for x in (0,18):
            box((x+2,6,x+12,17),3)
            box((x+4.5,8.5,x+9.5,14.5),1,0)
        shape((7.5,3),(24.5,3),(23.5,12.8),(21,17),(17.6,19.6),(17.6,23.5),(21,24.9),(22.5,28),(9.5,28),(11,24.9),(14.4,23.5),(14.4,19.6),(11,17),(8.5,12.8))
    elif name == "settings":
        gear = [radial(16,16,r,i*pi/4+t) for i in range(8) for r,t in
                ((10,-.39),(10,-.25),(13.6,-.17),(13.6,.17),(10,.25))]
        shape(*gear)
        oval((10.7,10.7,21.3,21.3),0)
    elif name == "pitch":
        box((1.4,5.5,30.6,26.5),1.7)
        box((4,8,28,24),.4,0)
        line((16,8),(16,24),width=1.7)
        oval((11.7,11.7,20.3,20.3))
        oval((13.4,13.4,18.6,18.6),0)
        line((3,12),(7,12),(7,20),(3,20),width=1.6)
        line((29,12),(25,12),(25,20),(29,20),width=1.6)
    elif name in ("squad","footballer"):
        positions = ((9,10),(23,10)) if name=="squad" else ((16,10),)
        for x,y in positions:
            oval((x-4.4,y-5,x+4.4,y+4))
            box((x-6.5,y+6,x+6.5,y+16),4)
            box((x-6.5,y+12,x+6.5,y+17))
    elif name == "calendar":
        box((3,6,29,29),2)
        box((7,2,10,9),1)
        box((22,2,25,9),1)
        box((6,12,26,25),1,0)
        line((10,18),(14,22),(22,15),width=2.5)
    elif name in ("flag","right-corner","left-corner"):
        box((6,3,8.8,28),1)
        shape((8,3.5),(18,3.5),(26,7),(18,12),(8,12))
        if name != "flag":
            line((3,24),(8,28),(28,28),width=2)
            oval((15,20,19.5,24.5))
        if name=="left-corner":
            return ImageOps.mirror(a.mask)
    elif name == "new":
        box((3,3,29,29),3)
        box((14,8,18,24),1,0)
        box((8,14,24,18),1,0)
    elif name in ("continue","load-lineup"):
        shape((2,8),(12,8),(15,11),(28,11),(28,14),(2,14))
        shape((2,15),(30,15),(27,27),(3,27))
        if name=="continue":
            shape((13,17),(13,25),(20,21),fill=0)
        else:
            line((16,17),(16,24),width=2,fill=0)
            line((12,21),(16,25),(20,21),width=2,fill=0)
    elif name == "ranking":
        box((3,16,10,27),1)
        box((12,9,20,27),1)
        box((22,19,29,27),1)
        shape((16,2),(17,4),(19.5,4.3),(17.8,6),(18.2,8),(16,7),(13.8,8),(14.2,6),(12.5,4.3),(15,4))
    elif name in ("save","save-lineup"):
        shape((4,3),(23,3),(28,8),(28,28),(4,28))
        box((9,4.5,21,11),.7,0)
        box((18,5,20,10))
        box((9,17,23,26),1,0)
        line((12,21),(20,21),width=1.8)
    elif name == "tactics":
        box((2,5,30,27),2)
        box((4.8,7.8,27.2,24.2),1,0)
        for x,y in ((8,19),(16,15),(23,10.8)):
            oval((x-2,y-2,x+2,y+2))
        line((8,19),(13,14),(16,15),(22,11),width=1.65)
        line((20,19),(24,22),width=1.6)
        line((24,19),(20,22),width=1.6)
    elif name in ("transfer","substitute"):
        shape((3,9),(20,9),(20,4),(29,11),(20,17),(20,13),(3,13))
        shape((29,19),(12,19),(12,15),(3,21),(12,28),(12,23),(29,23))
    elif name in ("contract","news","quests","empty"):
        box((5,4,26,29),2)
        if name=="news":
            box((8,8,15,15),1,0)
            for y in (8,13):
                line((17,y),(23,y),width=1.7,fill=0)
            for y in (19,23):
                line((8,y),(23,y),width=1.7,fill=0)
        elif name=="contract":
            for y in (9,13):
                line((9,y),(21,y),width=1.8,fill=0)
            line((9,23),(13,19),(14,22),(17,20),(22,20),width=1.7,fill=0)
        else:
            box((11,2,21,7),2)
            if name=="quests":
                for y in (12,20):
                    line((8,y),(10,y+2),(13,y-2),width=1.6,fill=0)
                    line((16,y),(22,y),width=1.8,fill=0)
            else:
                box((8,9,23,25),1,0)
                line((12,17),(19,17),width=1.8)
    elif name == "finance":
        box((3,8,28,26),2)
        shape((5,7),(23,3),(25,7))
        box((19,14,29,21),2,0)
        box((20,15,30,20),1)
        oval((22,16.5,24,18.5),0)
    elif name == "international":
        oval((3,3,29,29))
        oval((6,6,26,26),0)
        oval((10,3,22,29))
        oval((12.5,5.4,19.5,26.6),0)
        line((5,16),(27,16),width=2.4)
    elif name == "manager":
        box((10,5,22,13),2)
        box((12.8,7.5,19.2,12),1,0)
        box((2.5,10.5,29.5,26),2)
        line((4,17),(28,17),width=1.8,fill=0)
        box((13.5,15.8,18.5,19.3),1)
    elif name == "messages":
        box((2,6,30,26),2)
        line((4,8),(16,17),(28,8),width=2.2,fill=0)
    elif name=="statistics":
        line((4,5),(4,27),(29,27),width=2.2)
        for x,y in ((8,18),(15,13),(22,7)):
            box((x,y,x+4.5,24),.7)
    elif name=="match":
        # Side view of a referee whistle, with the sound chamber cut out.
        oval((3,12,18.5,27.5))
        shape((9,12),(20,12),(27,8),(30,13),(18,20),(12,20))
        oval((7.3,16.3,14.2,23.2),0)
        line((16,3),(16,7.8),width=2)
        line((10,5),(12,9),width=2)
    elif name=="stadium":
        oval((2,7.5,30,19))
        oval((5.3,10.2,26.7,15.5),0)
        shape((2.6,17),(7,20),(16,21.7),(25,20),(29.4,17),(26.5,24),(16,27),(5.5,24))
        for x in (6,25):
            line((x,9),(x,4),width=1.7)
            box((x-2.1,3,x+2.1,5),.5)
    elif name=="kit":
        shape((10,4),(13,5),(16,7),(19,5),(22,4),(30,10),(26,16),(22,14),(22,28),(10,28),(10,14),(6,16),(2,10))
        line((12,4.6),(16,8),(20,4.6),width=1.5,fill=0)
    elif name=="camera":
        box((3,8,29,26),2)
        shape((9,9),(12,5),(20,5),(23,9))
        oval((10.8,11.8,21.2,22.2),0)
        oval((13,14,19,20))
    elif name=="home":
        shape((2,15),(16,3),(30,15),(26,15),(26,28),(18.5,28),(18.5,19),(13.5,19),(13.5,28),(6,28),(6,15))
    elif name=="training":
        for x,y in ((7.5,7),(24.5,7),(3.4,11),(28.6,11)):
            box((x-1.8,y,x+1.8,32-y),1)
        box((8,14,24,18),1)
    elif name=="upgrade":
        shape((3,18),(11,10),(16,14),(24,6),(20,6),(20,3),(30,3),(30,13),(27,13),(27,9),(16,20),(11,16),(5,22))
        box((4,26,28,29),1)
    elif name=="captain":
        box((2,8,30,24),3)
        oval((11,10,22,22),0)
        oval((14,12.8,19.2,19.3))
        box((17,14,22.5,18))
    elif name=="free-kick":
        oval((3,21,10,28))
        line((5,18),(9,13),(16,10),(23,11),width=2.5)
        shape((20,5),(29,12),(19,15),(23,11))
    elif name=="penalty":
        line((3,20),(3,7),(29,7),(29,20),width=3)
        line((3,20),(8,16),(24,16),(29,20),width=1.6)
        oval((12,20,20,28))
    elif name=="attack":
        for x in (3,14):
            shape((x,6),(x+5,6),(x+14,16),(x+5,26),(x,26),(x+9,16))
    elif name=="defence":
        shape((4,6),(16,2),(28,6),(27,16),(23,23),(16,29),(9,23),(5,16))
        shape((16,6),(24,8),(23.5,15),(20,20),(16,24),fill=0)
    elif name=="offside":
        line((4,19),(24,4),width=2.7)
        for x,y in ((8,21),(14,17),(21,13)):
            oval((x-2.2,y-2.2,x+2.2,y+2.2))
        shape((18,26),(26,21),(23,19),(30,18),(29,25),(27,23),(20,29))
    elif name in ("left-foot","right-foot"):
        oval((9,3,22,19))
        shape((9,11),(20,10),(17,19),(16,22),(10,21))
        oval((9.3,23,16.6,29))
        if name=="right-foot":
            return ImageOps.mirror(a.mask)
    elif name=="assigned":
        oval((3,3,29,29))
        line((8,16),(13.5,21),(24,11),width=3,fill=0)
    elif name in ("left","right"):
        shape((21,4),(25,7),(15,16),(25,25),(21,28),(8,16))
        if name=="right":
            return ImageOps.mirror(a.mask)
    elif name=="handshake":
        shape((1,11),(6,6),(11,10),(7,18))
        shape((31,11),(26,6),(21,9),(26,18))
        shape((8,19),(12,11),(17,9),(20,10),(16,14),(13,15),(14,17),(17,16),(20,14),(25,19),(22,22),(19,25),(16,26))
        line((16,23),(19,26),width=1,fill=0)
        line((19,21),(22,24),width=1,fill=0)
    elif name=="award":
        oval((6,2,26,22))
        shape((7,19),(12,23),(15,23),(10,30),(9,26),(5,26))
        shape((25,19),(20,23),(17,23),(22,30),(23,26),(27,26))
        shape(*(radial(16,12,6.2 if i%2==0 else 2.8,-pi/2+i*pi/5) for i in range(10)),fill=0)
    else:
        raise ValueError(f"Unknown menu symbol {name}")
    return a.mask


MAIN = ("ball","clapperboard","trophy","settings","pitch","squad","calendar","flag","footballer","new","continue")
HEADERS = ("calendar","ranking","save","squad","tactics","transfer","contract","finance","trophy","international",
           "manager","messages","news","settings","statistics","match","stadium","kit","camera","home","training","upgrade","quests")
EDITOR = ("captain","right-corner","left-corner","free-kick","penalty","attack","defence","offside","substitute",
          "save-lineup","load-lineup","tactics","left-foot","right-foot","assigned","footballer")


def atlas(names, columns, cell=CELL, ink=WHITE):
    rows = (len(names)+columns-1)//columns
    image = Image.new("RGBA",(cell*columns,cell*rows), (*ink,0))
    regions = []
    for slot,name in enumerate(names):
        mask = symbol(name).resize((cell,cell),Image.Resampling.LANCZOS)
        bounds = mask.point(lambda x: 255 if x>8 else 0).getbbox()
        dx, dy = (round((cell-bounds[0]-bounds[2])/2), round((cell-bounds[1]-bounds[3])/2))
        centred = Image.new("L",(cell,cell))
        centred.paste(mask,(dx,dy))
        x, y = slot%columns*cell, slot//columns*cell
        sprite = Image.new("RGBA",(cell,cell),ink)
        sprite.putalpha(centred)
        image.paste(sprite,(x,y))
        regions.append({"id":slot,"name":name,"bounds":[x,y,x+cell,y+cell],
                        "artwork_bounds":[x+bounds[0]+dx,y+bounds[1]+dy,x+bounds[2]+dx,y+bounds[3]+dy]})
    return image, regions


def save(image, payload, artwork=None):
    output = BytesIO()
    image.save(output,format="PNG",optimize=True)
    for path in (payload,artwork):
        if path:
            (ROOT/path).write_bytes(output.getvalue())


def build():
    main,_ = atlas(MAIN,len(MAIN),64)
    save(main,"data/frontdoor_menu_icons.bin")
    headers,rows = atlas(HEADERS,5)
    for row in rows:
        row["id"] += 1
    save(headers,"data/master_league_headers_v8.bin","art/master-league/header-icons-v8.png")
    catalog = dict(image="header-icons-v8.png",width=headers.width,height=headers.height,canvas_size=CELL,sprites=rows)
    (ROOT/"art/master-league/header-icons-v8.json").write_text(json.dumps(catalog,indent=2)+"\n",encoding="utf8")
    editor,rows = atlas(EDITOR,4)
    rows[-1]["name"] = "portrait-fallback"
    save(editor,"data/gameplan_icons_v1.bin","art/gameplan/icons-v1.png")
    catalog = dict(image="icons-v1.png",size=list(editor.size),canvas_size=CELL,sprites=rows)
    (ROOT/"art/gameplan/icons-v1.json").write_text(json.dumps(catalog,indent=2)+"\n",encoding="utf8")
    for names,payload,path in (
        (("left","right","handshake","empty"),"master_league_icons_v4","master-league/office-icons-v4"),
        (("trophy","international","manager","award"),"master_league_emblems_v7","master-league/career-emblems-v7"),
        (("kit","ranking","settings","save"),"competition_actions_v1","competition/actions-v1"),
    ):
        image,_ = atlas(names,2,128,NAVY if payload=="competition_actions_v1" else WHITE)
        save(image,f"data/{payload}.bin",f"art/{path}.png")
    old_menu,_ = atlas(("ball","trophy","settings","clapperboard"),2,256)
    mask = old_menu.getchannel("A")
    save(mask,"art/main_menu/icons-mask-v1.png")
    save(Image.merge("RGBA",(mask,)*4),"data/main_menu_icons.bin","art/main_menu/icons-runtime.png")


if __name__ == "__main__":
    build()
