"""Portable CYOL/CYOT project, kit template, and Switch export."""

import base64
from io import BytesIO
from pathlib import Path
import random
import struct
import tempfile

from PIL import Image, ImageColor, ImageDraw, ImageOps

ROLES = ("GK", "CB", "LB", "RB", "DMF", "CMF", "LMF", "RMF", "AMF", "LWF", "RWF", "SS", "CF")
KITS = ("Home", "Away", "Goalkeeper")
SQUAD = (0, 2, 1, 1, 3, 5, 4, 5, 9, 12, 10, 0, 1, 3, 4, 8, 10, 12)
KIT_SIZE = (256, 384)
PC_KIT_SIZES = ((1024, 1024), (2048, 2048))
LOGO_SIZE = (256, 256)
AVATAR_SIZE = (64, 64)
MAX_IMAGE = 4 * 1024 * 1024
MAX_SOURCE_IMAGE = 12 * 1024 * 1024
NAMES = ("Aditya", "Arman", "Bagas", "Bayu", "Damar", "Dimas", "Fajar", "Fikri",
         "Galih", "Hadi", "Ilham", "Jaya", "Nanda", "Rafi", "Raka", "Reza", "Yoga", "Zaki")
SURNAMES = ("Angkasa", "Kusuma", "Mahendra", "Nugraha", "Pratama", "Saputra", "Wijaya")


def new_league(name="My League"):
    return {"name": name, "logo": "", "teams": []}


def new_team(ident, name="My Club", code="MYC", seed=None):
    rng = random.Random(seed)
    names = rng.sample(NAMES, len(SQUAD))
    players = [
        {"id": i + 1, "name": f"{first} {rng.choice(SURNAMES)}", "shirt": i + 1,
         "role": role, "overall": rng.randint(61, 73), "height": rng.randint(170, 191),
         "weight": rng.randint(64, 84), "face": rng.randrange(8), "hair": rng.randrange(8),
         "skin": rng.randrange(6)}
        for i, (first, role) in enumerate(zip(names, SQUAD))
    ]
    return {"id": ident, "name": name, "code": code, "logo": "", "players": players,
            "kits": [{"color": c, "trim": t, "pattern": p, "png": ""} for c, t, p in (
                ("#1649A2", "#FFFFFF", "Vertical"), ("#F3F7FC", "#DC213D", "Solid"),
                ("#E9B824", "#172744", "Solid"))]}


def png(image):
    stream = BytesIO()
    image.save(stream, format="PNG")
    return stream.getvalue()


def png_read(data, expected, transparent=False):
    if not 0 < len(data) <= MAX_IMAGE:
        raise ValueError("Ukuran file PNG di luar batas.")
    with Image.open(BytesIO(data), formats=["PNG"]) as source:
        if source.size != expected:
            raise ValueError(f"Ukuran PNG harus {expected[0]} × {expected[1]}.")
        image = source.convert("RGBA")
    if transparent:
        low, high = image.getchannel("A").getextrema()
        if low != 0 or high == 0:
            raise ValueError("Logo harus punya latar transparan dan gambar yang terlihat.")
    return image


def image_data(path, expected, transparent=False):
    file = Path(path)
    if file.stat().st_size > MAX_IMAGE:
        raise ValueError("Ukuran file PNG di luar batas.")
    return base64.b64encode(png(png_read(file.read_bytes(), expected, transparent))).decode()


def image_from_project(data, expected, transparent=False):
    if len(data) > MAX_IMAGE * 2:
        raise ValueError("Ukuran gambar proyek di luar batas.")
    return png_read(base64.b64decode(data, validate=True), expected, transparent)


def import_kit_data(path):
    file = Path(path)
    if file.stat().st_size > MAX_SOURCE_IMAGE:
        raise ValueError("Ukuran file kit maksimal 12 MB.")
    with Image.open(file, formats=["PNG"]) as source:
        if source.size != KIT_SIZE and source.size not in PC_KIT_SIZES:
            raise ValueError("Atlas kit PNG harus 256 × 384, 1024 × 1024, atau 2048 × 2048.")
        # FL27 and Uniform16 share the same islands. Scale each axis independently.
        image = source.convert("RGBA").resize(KIT_SIZE, Image.Resampling.BICUBIC)
    return base64.b64encode(png(image)).decode("ascii")


def import_avatar_data(path):
    file = Path(path)
    if file.stat().st_size > MAX_SOURCE_IMAGE:
        raise ValueError("Ukuran file avatar maksimal 12 MB.")
    with Image.open(file, formats=["PNG", "JPEG", "WEBP"]) as source:
        if min(source.size) < 16 or max(source.size) > 4096:
            raise ValueError("Lebar dan tinggi avatar harus antara 16 dan 4096 piksel.")
        image = ImageOps.fit(ImageOps.exif_transpose(source).convert("RGBA"),
                            AVATAR_SIZE, Image.Resampling.LANCZOS)
    if not image.getchannel("A").getbbox():
        raise ValueError("Avatar harus berisi gambar yang terlihat.")
    return base64.b64encode(png(image)).decode("ascii")


def player_avatar(player):
    data = player.get("avatar", "")
    return image_from_project(data, AVATAR_SIZE) if data else None


def default_crest(code, primary="#1649A2", secondary="#E82D4E"):
    image = Image.new("RGBA", LOGO_SIZE)
    draw = ImageDraw.Draw(image)
    shape = [(29, 38), (227, 38), (221, 153), (197, 189), (128, 230), (59, 189), (35, 153)]
    draw.polygon(shape, fill="#0F2042", outline="#EAF1FC", width=6)
    draw.polygon([(43, 51), (213, 51), (207, 143), (128, 204), (49, 143)], fill=primary)
    draw.polygon([(128, 51), (213, 51), (207, 143), (128, 204)], fill=secondary)
    draw.rectangle((58, 105, 198, 150), fill="#0F2042")
    from PIL import ImageFont
    draw.text((128, 128), code, font=ImageFont.load_default(size=37), anchor="mm", fill="white")
    return image


def crest(record, label):
    data = record.get("logo", "")
    return image_from_project(data, LOGO_SIZE, True) if data else default_crest(label)


def kit_template(spec, logo):
    if spec.get("png"):
        return image_from_project(spec["png"], KIT_SIZE)
    return build_kit_atlas(spec, logo)


# Measured from the FL27 kit layout after conversion to Uniform16 and checked
# against the player mesh UVs. These are original flat fills and guide lines.
KIT_REGIONS = {
    "back": (85, 5, 171, 132),
    "front": (85, 196, 171, 353),
    "sleeve_left": (58, 130, 87, 219),
    "sleeve_right": (169, 130, 198, 219),
    "sock_left": (0, 118, 49, 219),
    "sock_right": (207, 118, 255, 219),
    "shorts_left": (0, 219, 84, 377),
    "shorts_right": (172, 219, 255, 377),
}


def build_kit_atlas(spec, logo=None):
    primary, trim = ImageColor.getrgb(spec["color"]), ImageColor.getrgb(spec["trim"])
    image = Image.new("RGBA", KIT_SIZE, primary)
    draw = ImageDraw.Draw(image)

    for name in ("shorts_left", "shorts_right"):
        draw.rectangle(KIT_REGIONS[name], fill=trim)
    draw.rectangle((0, 121, 48, 132), fill=trim)
    draw.rectangle((207, 121, 255, 132), fill=trim)
    draw.ellipse((116, 170, 140, 198), fill=trim)

    pattern = spec["pattern"]
    for name in ("front", "back"):
        left, top, right, bottom = KIT_REGIONS[name]
        if pattern == "Vertical":
            for x in (left + 9, left + 37, left + 65):
                draw.rectangle((x, top, x + 11, bottom), fill=trim)
        elif pattern == "Horizontal":
            for y in range(top + 14, bottom - 9, 27):
                draw.rectangle((left, y, right, y + 8), fill=trim)

    if logo is not None:
        image.alpha_composite(logo.resize((15, 15), Image.Resampling.LANCZOS), (136, 205))
    return image


def blank_kit_template(guides=False, size=KIT_SIZE):
    image = build_kit_atlas({"color": "#EEEEEE", "trim": "#C5CBD4", "pattern": "Solid"})
    if size != KIT_SIZE:
        image = image.resize(size, Image.Resampling.NEAREST)
    if guides:
        from PIL import ImageFont
        draw = ImageDraw.Draw(image)
        sx, sy = size[0] / KIT_SIZE[0], size[1] / KIT_SIZE[1]
        font = ImageFont.load_default(size=round(10 * sy))
        for name, (left, top, right, bottom) in KIT_REGIONS.items():
            box = (int(left * sx), int(top * sy), min(size[0]-1, round((right+1)*sx)-1),
                   min(size[1]-1, round((bottom+1)*sy)-1))
            draw.rectangle(box, outline="#1854A6", width=max(1, round(sx)))
            draw.text(((box[0]+box[2])/2, (box[1]+box[3])/2), name.split("_")[0].upper(),
                      anchor="mm", font=font, fill="#123B6B", stroke_width=max(1, round(sx/2)),
                      stroke_fill="white")
    return image


def kit_preview(texture):
    preview = Image.new("RGBA", (256, 256))
    cutouts = (
        ("sleeve_left", [(87, 25), (58, 42), (42, 75), (67, 89), (87, 68)]),
        ("sleeve_right", [(169, 25), (198, 42), (214, 75), (189, 89), (169, 68)]),
        ("front", [(85, 48), (85, 25), (110, 20), (128, 33), (146, 20), (171, 25),
                   (171, 48), (169, 143), (87, 143)]),
        ("shorts_left", [(86, 150), (127, 150), (127, 178), (119, 194), (79, 194)]),
        ("shorts_right", [(129, 150), (170, 150), (177, 194), (137, 194), (129, 178)]),
        ("sock_left", [(91, 199), (111, 199), (108, 239), (89, 239)]),
        ("sock_right", [(145, 199), (165, 199), (167, 239), (148, 239)]),
    )
    for name, points in cutouts:
        left, upper = min(x for x, _ in points), min(y for _, y in points)
        right, lower = max(x for x, _ in points), max(y for _, y in points)
        mask = Image.new("L", preview.size)
        ImageDraw.Draw(mask).polygon(points, fill=255)
        layer = Image.new("RGBA", preview.size)
        x0, y0, x1, y1 = KIT_REGIONS[name]
        part = texture.crop((x0, y0, x1+1, y1+1))
        layer.paste(part.resize((right-left+1, lower-upper+1), Image.Resampling.BILINEAR), (left, upper))
        preview.paste(layer, mask=mask)
        ImageDraw.Draw(preview).polygon(points, outline="#24344D", width=2)
    return preview


def text_field(value, size):
    value = value.strip()
    if not value or len(value) >= size or not all(32 <= ord(c) <= 126 for c in value):
        raise ValueError(f'Nama wajib berisi 1–{size-1} karakter Latin dasar. Nilai: "{value}"')
    return value.encode("ascii").ljust(size, b"\0")


def player_record(player):
    keys = ("shirt", "role", "overall", "height", "weight", "face", "hair", "skin")
    limits = ((1, 99), (0, 12), (40, 99), (150, 210), (45, 110), (0, 255), (0, 255), (0, 5))
    values = [int(player[key]) for key in keys]
    for key, value, (low, high) in zip(keys, values, limits):
        if not low <= value <= high:
            raise ValueError(f'{player["name"]}: {key} harus {low}–{high}.')
    ident = int(player["id"])
    if not 0 < ident <= 0xffffffff:
        raise ValueError("ID pemain di luar batas.")
    return struct.pack("<I32s8B", ident, text_field(player["name"], 32), *values)


def export_pack(project, path):
    leagues = project["leagues"]
    teams = [(i, t) for i, league in enumerate(leagues) for t in league["teams"]]
    if not 1 <= len(leagues) <= 4 or not 1 <= len(teams) <= 12:
        raise ValueError("Paket mendukung 1–4 liga dan 1–12 klub.")
    payload = bytearray()
    avatars = bytearray()
    has_avatar = False
    for league in leagues:
        if not league["teams"]:
            raise ValueError(f'{league["name"]}: tambahkan setidaknya satu klub.')
        payload.extend(text_field(league["name"], 40))
        payload.extend(crest(league, "LGA").resize((128, 128), Image.Resampling.LANCZOS).tobytes())
    ids = set()
    for league, team in teams:
        ident, code = int(team["id"]), team["code"].strip().upper()
        if ident in ids or not 0 < ident < 0x40000000:
            raise ValueError("ID klub tidak valid atau ganda.")
        ids.add(ident)
        if len(code) != 3 or any(not "A" <= c <= "Z" for c in code):
            raise ValueError(f'{team["name"]}: inisial harus tiga huruf A–Z.')
        payload.extend(struct.pack("<II36s4s", ident, league, text_field(team["name"], 36), code.encode()))
        logo = crest(team, code)
        payload.extend(logo.resize((128, 128), Image.Resampling.LANCZOS).tobytes())
        players = team["players"]
        if (len(players) != 18 or players[0]["role"] != 0 or
                any(p["role"] == 0 for p in players[1:11]) or
                not any(p["role"] == 0 for p in players[11:]) or
                len({p["shirt"] for p in players}) != 18 or len({p["id"] for p in players}) != 18):
            raise ValueError(f'{team["name"]}: skuad wajib 18 pemain, nomor unik, 1 GK starter dan 1 GK cadangan.')
        for player in players:
            payload.extend(player_record(player))
            avatar = player_avatar(player)
            avatars.append(int(avatar is not None))
            if avatar is not None:
                avatars.extend(avatar.tobytes())
                has_avatar = True
        if len(team["kits"]) != 3:
            raise ValueError("Klub membutuhkan kit kandang, tandang, dan kiper.")
        for spec in team["kits"]:
            texture = kit_template(spec, logo)
            thumbnail = png(kit_preview(texture))
            payload.extend(struct.pack("<I", len(thumbnail)))
            payload.extend(texture.tobytes())
            payload.extend(thumbnail)
    if has_avatar:
        payload.extend(avatars)
    digest = 0xcbf29ce484222325
    for byte in payload:
        digest = ((digest ^ byte) * 0x100000001b3) & 0xffffffffffffffff
    path = Path(path)
    with tempfile.NamedTemporaryFile(dir=path.parent, suffix=".tmp", delete=False) as stream:
        temporary = Path(stream.name)
        version = b"FNXCYL02" if has_avatar else b"FNXCYL01"
        stream.write(struct.pack("<8sIIQ", version, len(leagues), len(teams), digest))
        stream.write(payload)
    try:
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def demo_project():
    league = new_league("NUSANTARA LEAGUE")
    home = new_team(1, "GARUDA JAKARTA", "GRD", seed=12)
    away = new_team(2, "SAMUDRA SURABAYA", "SMD", seed=28)
    away["kits"][0].update(color="#B72C48", trim="#1F2042", pattern="Horizontal")
    away["kits"][1].update(color="#0C6B64", trim="#F0E7B3")
    home["players"][0]["name"] = "Damar Wiratama"
    away["players"][10]["name"] = "Bagas Samudra"
    league["teams"] = [home, away]
    return {"version": 1, "leagues": [league]}
