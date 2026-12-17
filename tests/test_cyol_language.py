"""Exercise the Windows creator without a real user profile or game assets."""
import copy
from pathlib import Path
from string import Formatter

import pytest


@pytest.fixture
def creator(monkeypatch, tmp_path):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / "tools"))
    monkeypatch.setenv("APPDATA", str(tmp_path))
    pytest.importorskip("tkinter")
    import cyol_editor
    return cyol_editor


@pytest.fixture(scope="module")
def tk_root():
    tk = pytest.importorskip("tkinter")
    try:
        root = tk.Tk()
    except tk.TclError as error:
        if "display" in str(error).lower():
            pytest.skip(f"Tk display unavailable: {error}")
        raise
    root.withdraw()
    yield root
    root.destroy()


@pytest.fixture
def editor(creator, tk_root):
    root = creator.tk.Toplevel(tk_root)
    root.withdraw()
    try:
        window = creator.Editor(root)
        root.update()
        yield window
    finally:
        root.destroy()


def switch(editor, language):
    editor.language.set(language)
    editor.change_language()
    editor.root.update()


def test_messages_and_preference_fallback(creator):
    from cyol_i18n import TEXT
    for key, pair in TEXT.items():
        assert len(pair) == 2 and all(pair)
        fields = [{f for _, f, _, _ in Formatter().parse(text) if f} for text in pair]
        assert fields[0] == fields[1], key
    path = creator.preference_path()
    assert creator.read_language() == "id"
    path.parent.mkdir()
    path.write_bytes(b"unknown")
    assert creator.read_language() == "id"
    path.write_bytes(b"\xff")
    assert creator.read_language() == "id"


def test_editor_preserves_pending_edits_and_status(editor, creator, monkeypatch):
    assert editor.tabs.tab(1, "text") == "Skuad"
    editor.tabs.select(1)
    editor.players.selection_set("12")
    editor.root.update()
    editor.player_vars["name"].set("Pending Name")
    editor.name.set("Garuda FC")
    before = copy.deepcopy(editor.project)
    switch(editor, "en")
    assert creator.read_language() == "en"
    assert editor.dirty and editor.project == before
    assert editor.tabs.index("current") == 1
    assert editor.tabs.tab(1, "text") == "Squad"
    assert editor.players.heading("name")["text"] == "Player"
    assert editor.players.set("12", "lineup") == "Substitute"
    assert editor.player_index == 12
    assert editor.player_vars["name"].get() == "Pending Name"
    assert editor.status.get() == "You have unsaved changes."
    errors = []
    monkeypatch.setattr(creator.messagebox, "showerror", lambda title, text, **kw: errors.append(text))
    editor.player_vars["height"].set("999")
    editor.apply_player()
    assert "Height" in errors[-1] and "Pending Name" in errors[-1]
    switch(editor, "id")
    editor.apply_player()
    assert "Tinggi" in errors[-1] and "Pending Name" in errors[-1]
    editor.player_vars["height"].set("178")
    editor.apply_player()
    assert editor.record(True)["players"][12]["name"] == "Pending Name"
    assert creator.read_language() == "id"


def test_kit_selection_and_export_are_language_independent(editor, creator, tmp_path, monkeypatch):
    editor.tabs.select(2)
    editor.kit_kind.current(1)
    editor.refresh_kit()
    assert editor.kit_kind.get() == "Tandang"
    source = editor.record(True)["kits"][1]
    assert editor.kit() is source
    creator.export_pack(editor.project, tmp_path / "before.fnx")
    switch(editor, "en")
    assert editor.kit() is source and editor.kit_kind.get() == "Away"
    assert not editor.dirty
    creator.export_pack(editor.project, tmp_path / "after.fnx")
    assert (tmp_path / "before.fnx").read_bytes() == (tmp_path / "after.fnx").read_bytes()
    editor.kit_pattern.current(2)
    editor.change_pattern()
    assert source["pattern"] == "Horizontal"
    editor.template_size.set("Switch 256 × 384")
    monkeypatch.setattr(creator.filedialog, "asksaveasfilename", lambda **kw: str(tmp_path / "kit.png"))
    editor.save_template()
    blank = (tmp_path / "kit.png").read_bytes()
    switch(editor, "id")
    editor.save_template()
    assert (tmp_path / "kit.png").read_bytes() == blank
    assert (tmp_path / "kit-panduan.png").read_bytes() != (tmp_path / "kit-guide.png").read_bytes()
    assert editor.kit_kind.current() == 1 and editor.kit_pattern.current() == 2


def test_language_change_on_empty_league_and_read_only_profile(editor, creator, monkeypatch, tmp_path):
    editor.new_project()
    editor.root.update()
    assert editor.record(True) is None
    monkeypatch.setattr(creator, "preference_path", lambda: tmp_path)
    switch(editor, "en")
    assert not editor.dirty and editor.tabs.tab(1, "state") == "disabled"
    editor.add_team()
    editor.root.update()
    assert editor.record(True)["name"] == "My Club"
    switch(editor, "id")
    assert editor.record(True)["name"] == "My Club"
