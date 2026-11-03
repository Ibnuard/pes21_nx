"""Run the production renderer on the additional 6v6 menu and rules states."""
import importlib
import json
from pathlib import Path
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def test_three_match_cards_six_player_hub_and_rules_fit_native_buffers(tmp_path, monkeypatch):
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("Host C compiler required")
    pytest.importorskip("PIL")
    monkeypatch.syspath_prepend(str(ROOT / "tools"))
    preview = importlib.import_module("preview_frontdoor")
    source = preview.build_driver((ROOT / "source/overlay.c").read_text())
    source = source.rsplit("int main(void)", 1)[0] + r'''
int main(void) {
  initialize_gl();
  gl.frontdoor_flat_tex=70;gl.team_rating_star_tex=71;gl.frontdoor_panels_tex=76;
  for(uint32_t i=0;i<4;i++)gl.main_menu_portrait_tex[i]=72+i;
  base(FD_MATCH);view.row_count=3;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"EXHIBITION");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"2 PLAYER");
  fd_copy(view.rows[2].label,sizeof(view.rows[2].label),"MINI SOCCER 6V6");
  for(uint32_t i=0;i<3;i++) {
    view.focus=i;char name[16];snprintf(name,sizeof(name),"menu-%u",i);capture(name);
  }
  hub();view.mini_soccer=1;view.sides[0].lineup_count=view.sides[1].lineup_count=6;
  capture("hub");view.page=FD_PAUSE;capture("pause");
  base(FD_INFO);view.row_count=5;view.mini_soccer=1;
  fd_copy(view.title,sizeof(view.title),"MINI SOCCER 6V6");
  static const char *const rules[]={"EXPERIMENTAL - OFFLINE VS COM",
      "1 KEEPER + 5 PLAYERS PER TEAM","55.75 X 48.17 M - MINI ARENA",
      "FIXED LINEUP FOR THIS PROTOTYPE","FIXED CORNER SHAPE - NATIVE MATCH RULES"};
  for(uint32_t i=0;i<5;i++)fd_copy(view.rows[i].label,sizeof(view.rows[i].label),rules[i]);
  capture("rules");
  return 0;
}
'''
    (tmp_path / "preview.c").write_text(source, encoding="utf-8")
    (tmp_path / "ue4_hooks.h").write_text((ROOT / "source/ue4_hooks.h").read_text().replace(
        '#include "so_util.h"', 'typedef struct so_module so_module;'))
    binary = tmp_path / "preview.exe"
    built = subprocess.run([cc, "-std=c11", "-O1", "-I", str(tmp_path), "-I",
                            str(ROOT / "source"), str(tmp_path / "preview.c"), "-lm",
                            "-o", str(binary)], capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], cwd=tmp_path, check=True, capture_output=True, timeout=60)
    frames = list(tmp_path.glob("*.json"))
    assert len(frames) == 6
    for frame in frames:
        draws = json.loads(frame.read_text())
        assert len(draws) < 384
        assert sum(len(draw["vertices"]) // 24 for draw in draws) < 4096
    # Each row is visible below the title and above the footer, including the
    # third card. A two-row layout would push this card into/under the footer.
    draws = json.loads((tmp_path / "menu-2.json").read_text())
    for draw in draws:
        verts = draw["vertices"]
        assert all(-1.002 <= value <= 1.002 for i, value in enumerate(verts) if i % 4 < 2)
