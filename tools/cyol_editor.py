"""FootballNX Create Your Own League and Team for Windows."""

import argparse
import json
from pathlib import Path
import tkinter as tk
from tkinter import colorchooser, filedialog, messagebox, ttk

from PIL import Image, ImageTk

from cyol_pack import (
    KITS, KIT_SIZE, LOGO_SIZE, PC_KIT_SIZES, ROLES, blank_kit_template, crest,
    demo_project, export_pack, image_data, import_avatar_data, import_kit_data,
    kit_preview, kit_template, new_league, new_team, player_avatar, png,
)

TITLE = "FootballNX League & Team Creator"
PROJECT_TYPES = [("Proyek FootballNX", "*.cyol.json"), ("JSON", "*.json")]


class Editor:
    def __init__(self, root):
        self.root = root
        self.project = demo_project()
        self.path = None
        self.selection = None
        self.dirty = False
        self.refreshing = False
        self.player_index = None
        self.images = {}
        self.status = tk.StringVar(value="Proyek contoh siap diekspor.")
        self.name, self.code = tk.StringVar(), tk.StringVar()
        self.kit_kind = tk.StringVar(value=KITS[0])
        self.kit_pattern = tk.StringVar()
        self.template_size = tk.StringVar(value="PC 2048 × 2048")
        self.player_vars = {key: tk.StringVar() for key in (
            "name", "shirt", "role", "overall", "height", "weight", "face", "hair", "skin")}

        root.title(TITLE)
        root.geometry("1120x750")
        root.minsize(900, 640)
        root.protocol("WM_DELETE_WINDOW", self.close)
        style = ttk.Style(root)
        style.configure("Title.TLabel", font=("Segoe UI", 20, "bold"), foreground="#0A285C")
        style.configure("Section.TLabel", font=("Segoe UI", 11, "bold"), foreground="#0A285C")
        style.configure("Treeview", rowheight=25)
        frame = ttk.Frame(root, padding=18)
        frame.pack(fill="both", expand=True)
        ttk.Label(frame, text="League & Team Creator", style="Title.TLabel").pack(anchor="w")
        toolbar = ttk.Frame(frame)
        toolbar.pack(fill="x", pady=(12, 14))
        for label, action in (("Proyek baru", self.new_project), ("Buka proyek", self.open),
                              ("Simpan proyek", self.save), ("Export ke Switch", self.export)):
            ttk.Button(toolbar, text=label, command=action).pack(side="left", padx=(0, 8))
        body = ttk.Panedwindow(frame, orient="horizontal")
        body.pack(fill="both", expand=True)
        sidebar = ttk.Frame(body, padding=(0, 0, 10, 0))
        body.add(sidebar, weight=1)
        self.tree = ttk.Treeview(sidebar, show="tree", selectmode="browse", height=12)
        self.tree.pack(fill="both", expand=True)
        self.tree.bind("<<TreeviewSelect>>", self.pick)
        actions = ttk.Frame(sidebar)
        actions.pack(fill="x", pady=(8, 0))
        for label, action in (("+ Liga", self.add_league), ("+ Tim", self.add_team), ("Hapus", self.delete)):
            ttk.Button(actions, text=label, command=action).pack(side="left", padx=(0, 3))

        self.tabs = ttk.Notebook(body)
        body.add(self.tabs, weight=3)
        identity = ttk.Frame(self.tabs, padding=16)
        squad = ttk.Frame(self.tabs, padding=16)
        kits = ttk.Frame(self.tabs, padding=16)
        self.tabs.add(identity, text="Identitas")
        self.tabs.add(squad, text="Skuad")
        self.tabs.add(kits, text="Kit")
        self.labelled(identity, "Nama", self.name, 0)
        self.code_entry = self.labelled(identity, "Inisial tim", self.code, 1)
        self.logo = ttk.Label(identity)
        self.logo.grid(row=2, column=0, columnspan=2, pady=(16, 12), sticky="w")
        ttk.Button(identity, text="Impor logo PNG", command=self.import_logo).grid(row=3, column=0, sticky="w")
        ttk.Button(identity, text="Pakai logo bawaan", command=self.clear_logo).grid(row=3, column=1, sticky="w")
        ttk.Label(identity, text="Logo PNG 256 × 256 dengan latar transparan").grid(
            row=4, column=0, columnspan=2, sticky="w", pady=(7, 0))

        list_wrap = ttk.Frame(squad)
        list_wrap.pack(fill="both", expand=True)
        self.players = ttk.Treeview(list_wrap, columns=("shirt", "name", "role", "ovr", "lineup"),
                                    show="headings", height=8, selectmode="browse")
        scrollbar = ttk.Scrollbar(list_wrap, orient="vertical", command=self.players.yview)
        self.players.configure(yscrollcommand=scrollbar.set)
        scrollbar.pack(side="right", fill="y")
        self.players.pack(side="left", fill="both", expand=True)
        for column, label, width in (("shirt", "No.", 45), ("name", "Pemain", 170),
                                      ("role", "Posisi", 60), ("ovr", "OVR", 50), ("lineup", "Skuad", 90)):
            self.players.heading(column, text=label)
            self.players.column(column, width=width, stretch=column == "name")
        self.players.bind("<<TreeviewSelect>>", self.pick_player)
        editor = ttk.Frame(squad)
        editor.pack(fill="x", pady=(12, 0))
        for i, (key, label, limits) in enumerate((
            ("name", "Nama", None), ("shirt", "Nomor", (1, 99)), ("role", "Posisi", ROLES),
            ("overall", "Target OVR", (40, 99)), ("height", "Tinggi (cm)", (150, 210)),
            ("weight", "Berat (kg)", (45, 110)), ("face", "Wajah PES", (0, 255)),
            ("hair", "Rambut PES", (0, 255)), ("skin", "Warna kulit", (0, 5)),
        )):
            row, column = divmod(i, 3)
            ttk.Label(editor, text=label).grid(row=row * 2, column=column, sticky="w", padx=(0, 14))
            options = {"textvariable": self.player_vars[key], "width": 19}
            if key == "role":
                field = ttk.Combobox(editor, **options, values=limits, state="readonly")
            elif limits:
                field = ttk.Spinbox(editor, **options, from_=limits[0], to=limits[1])
            else:
                field = ttk.Entry(editor, **options)
            field.grid(row=row * 2 + 1, column=column, sticky="ew", padx=(0, 14), pady=(1, 7))
        ttk.Button(squad, text="Terapkan pemain", command=self.apply_player).pack(anchor="w")
        avatar = ttk.Frame(editor)
        avatar.grid(row=0, column=3, rowspan=6, sticky="n", padx=(6, 0))
        self.avatar_image = ttk.Label(avatar, anchor="center")
        self.avatar_image.pack(fill="x", pady=(0, 4))
        self.avatar_status = ttk.Label(avatar, text="Siluet bawaan")
        self.avatar_status.pack()
        self.avatar_import = ttk.Button(avatar, text="Impor avatar", command=self.import_avatar)
        self.avatar_import.pack(fill="x", pady=(4, 3))
        self.avatar_clear = ttk.Button(avatar, text="Hapus avatar", command=self.clear_avatar)
        self.avatar_clear.pack(fill="x")

        kit_control = ttk.Frame(kits)
        kit_control.pack(fill="x")
        kind = ttk.Combobox(kit_control, state="readonly", values=KITS, textvariable=self.kit_kind, width=15)
        kind.pack(side="left", padx=(0, 8))
        kind.bind("<<ComboboxSelected>>", self.refresh_kit)
        pattern = ttk.Combobox(kit_control, state="readonly",
                               values=("Solid", "Vertical", "Horizontal"), textvariable=self.kit_pattern, width=12)
        pattern.pack(side="left")
        pattern.bind("<<ComboboxSelected>>", self.change_pattern)
        ttk.Button(kit_control, text="Warna utama", command=lambda: self.change_color("color")).pack(side="left")
        ttk.Button(kit_control, text="Warna aksen", command=lambda: self.change_color("trim")).pack(side="left")
        self.kit_summary = ttk.Label(kits)
        self.kit_summary.pack(anchor="w", pady=(8, 0))
        previews = ttk.Frame(kits)
        previews.pack(fill="both", expand=True)
        self.kit_image, self.kit_atlas = ttk.Label(previews), ttk.Label(previews)
        self.kit_image.pack(side="left", padx=(5, 26))
        self.kit_atlas.pack(side="left")
        kit_actions = ttk.Frame(kits)
        kit_actions.pack(anchor="w")
        for label, action in (("Simpan template PNG", self.save_template), ("Impor desain PNG", self.import_kit),
                              ("Pakai template bawaan", self.clear_kit)):
            ttk.Button(kit_actions, text=label, command=action).pack(side="left", padx=(0, 5))
        ttk.Combobox(kit_actions, state="readonly", textvariable=self.template_size,
                     values=("PC 2048 × 2048", "Switch 256 × 384"), width=17).pack(side="left")
        ttk.Label(kits, text="Impor atlas PNG FL27 atau Switch. Template polos dan panduan disimpan terpisah.").pack(
            anchor="w", pady=(8, 0))
        ttk.Label(frame, textvariable=self.status).pack(fill="x", pady=(10, 0))
        self.name.trace_add("write", self.update_identity)
        self.code.trace_add("write", self.update_identity)
        self.rebuild("0:0")

    @staticmethod
    def labelled(frame, label, variable, row):
        ttk.Label(frame, text=label).grid(row=row, column=0, sticky="w", padx=(0, 15), pady=6)
        entry = ttk.Entry(frame, textvariable=variable, width=35)
        entry.grid(row=row, column=1, sticky="w")
        return entry

    def record(self, team_only=False):
        if self.selection is None:
            return None
        li, ti = self.selection
        league = self.project["leagues"][li]
        return league["teams"][ti] if ti is not None else None if team_only else league

    def mark(self, status="Perubahan belum disimpan."):
        self.dirty = True
        self.status.set(status)

    def rebuild(self, selected=None):
        self.tree.delete(*self.tree.get_children())
        for i, league in enumerate(self.project["leagues"]):
            self.tree.insert("", "end", iid=str(i), text=league["name"], open=True)
            for j, team in enumerate(league["teams"]):
                self.tree.insert(str(i), "end", iid=f"{i}:{j}", text=team["name"])
        if selected is None and self.tree.get_children():
            selected = self.tree.get_children()[0]
        if selected is not None and self.tree.exists(selected):
            self.tree.selection_set(selected)
            self.tree.focus(selected)
        self.pick()

    def pick(self, _event=None):
        items = self.tree.selection()
        self.refreshing = True
        self.selection = None
        if items:
            parts = items[0].split(":")
            self.selection = (int(parts[0]), int(parts[1]) if len(parts) == 2 else None)
        rec, team = self.record(), self.record(True)
        self.code_entry.configure(state="normal" if team else "disabled")
        self.name.set(rec["name"] if rec else "")
        self.code.set(team["code"] if team else "")
        self.tabs.tab(1, state="normal" if team else "disabled")
        self.tabs.tab(2, state="normal" if team else "disabled")
        self.refreshing = False
        self.refresh_logo()
        self.refresh_players()
        self.refresh_kit()

    def picture(self, widget, key, image, size):
        if image is None:
            widget.configure(image="")
            self.images.pop(key, None)
            return
        image.thumbnail(size)
        self.images[key] = ImageTk.PhotoImage(image)
        widget.configure(image=self.images[key])

    def refresh_logo(self):
        rec = self.record()
        self.picture(self.logo, "logo", crest(rec, rec.get("code", "LGA")[:3]) if rec else None, (160, 160))

    def update_identity(self, *_):
        rec = self.record()
        if self.refreshing or not rec:
            return
        rec["name"] = self.name.get()
        team = self.record(True)
        if team:
            team["code"] = self.code.get().upper()
        self.tree.item(self.tree.selection()[0], text=rec["name"])
        self.mark()

    def choose_image(self, size, transparent=False):
        path = filedialog.askopenfilename(filetypes=[("Gambar PNG", "*.png")], parent=self.root)
        if path:
            try:
                return image_data(path, size, transparent)
            except (OSError, ValueError) as error:
                self.error(error)
        return ""

    def import_logo(self):
        rec = self.record()
        if rec and (data := self.choose_image(LOGO_SIZE, True)):
            rec["logo"] = data
            self.refresh_logo()
            self.refresh_kit()
            self.mark()

    def clear_logo(self):
        if rec := self.record():
            rec["logo"] = ""
            self.refresh_logo()
            self.refresh_kit()
            self.mark()

    def refresh_players(self, selected=0):
        self.players.delete(*self.players.get_children())
        if team := self.record(True):
            for i, player in enumerate(team["players"]):
                self.players.insert("", "end", iid=str(i), values=(player["shirt"], player["name"],
                    ROLES[player["role"]], player["overall"], "Starter" if i < 11 else "Cadangan"))
            self.players.selection_set(str(selected))
        self.pick_player()

    def pick_player(self, _event=None):
        selection = self.players.selection()
        team = self.record(True)
        self.player_index = int(selection[0]) if selection and team else None
        player = team["players"][self.player_index] if self.player_index is not None else {}
        for key, variable in self.player_vars.items():
            variable.set(ROLES[player[key]] if key == "role" and key in player else player.get(key, ""))
        self.refresh_avatar(player)

    def refresh_avatar(self, player):
        photo = player_avatar(player)
        self.picture(self.avatar_image, "avatar", photo, (64, 64))
        self.avatar_status.configure(text="Avatar kustom" if photo else "Siluet bawaan")
        self.avatar_import.configure(state="normal" if player else "disabled")
        self.avatar_clear.configure(state="normal" if photo else "disabled")

    def import_avatar(self):
        team, index = self.record(True), self.player_index
        if team is None or index is None:
            return
        path = filedialog.askopenfilename(filetypes=[("Gambar avatar", "*.png *.jpg *.jpeg *.webp")],
                                          parent=self.root)
        if not path:
            return
        try:
            player = team["players"][index]
            player["avatar"] = import_avatar_data(path)
            self.refresh_avatar(player)
            self.mark(f'Avatar disimpan untuk {player["name"]}.')
        except (OSError, ValueError, Image.DecompressionBombError) as error:
            self.error(error)

    def clear_avatar(self):
        team, index = self.record(True), self.player_index
        if team is not None and index is not None:
            player = team["players"][index]
            player.pop("avatar", None)
            self.refresh_avatar(player)
            self.mark(f'{player["name"]} memakai siluet bawaan.')

    def apply_player(self):
        team = self.record(True)
        index = self.player_index
        if team is None or index is None:
            return
        try:
            player = dict(team["players"][index])
            for key, var in self.player_vars.items():
                player[key] = var.get().strip() if key == "name" else ROLES.index(var.get()) if key == "role" else int(var.get())
            from cyol_pack import player_record
            player_record(player)
            if any(p["shirt"] == player["shirt"] for i, p in enumerate(team["players"]) if i != index):
                raise ValueError("Nomor punggung sudah dipakai di tim ini.")
            team["players"][index] = player
            self.refresh_players(index)
            self.mark()
        except ValueError as error:
            self.error(error)

    def kit(self):
        team = self.record(True)
        return team["kits"][KITS.index(self.kit_kind.get())] if team else None

    def refresh_kit(self, _event=None):
        team, spec = self.record(True), self.kit()
        if not team:
            self.picture(self.kit_image, "kit", None, (256, 256))
            self.picture(self.kit_atlas, "atlas", None, (256, 300))
            return
        self.kit_pattern.set(spec["pattern"])
        self.kit_summary["text"] = "Desain PNG impor" if spec["png"] else f'{spec["color"]}   {spec["trim"]}'
        texture = kit_template(spec, crest(team, team["code"][:3]))
        self.picture(self.kit_image, "kit", kit_preview(texture), (248, 248))
        self.picture(self.kit_atlas, "atlas", texture, (213, 320))

    def change_pattern(self, _event=None):
        if spec := self.kit():
            spec.update(pattern=self.kit_pattern.get(), png="")
            self.refresh_kit()
            self.mark()

    def change_color(self, key):
        if spec := self.kit():
            _, color = colorchooser.askcolor(spec[key], parent=self.root)
            if color:
                spec[key] = color
                spec["png"] = ""
                self.refresh_kit()
                self.mark()

    def clear_kit(self):
        if spec := self.kit():
            spec["png"] = ""
            self.refresh_kit()
            self.mark()

    def import_kit(self):
        spec = self.kit()
        if not spec:
            return
        path = filedialog.askopenfilename(filetypes=[("Atlas kit PNG", "*.png")], parent=self.root)
        if path:
            try:
                spec["png"] = import_kit_data(path)
                self.refresh_kit()
                self.mark()
            except (OSError, ValueError, Image.DecompressionBombError) as error:
                self.error(error)

    def save_template(self):
        pc = self.template_size.get().startswith("PC")
        size = PC_KIT_SIZES[-1] if pc else KIT_SIZE
        filename = "kit-template-fl27.png" if pc else "kit-template-switch.png"
        path = filedialog.asksaveasfilename(defaultextension=".png", initialfile=filename,
                                            filetypes=[("PNG", "*.png")], parent=self.root)
        if path:
            try:
                destination = Path(path)
                destination.write_bytes(png(blank_kit_template(size=size)))
                destination.with_stem(destination.stem + "-panduan").write_bytes(
                    png(blank_kit_template(guides=True, size=size)))
                self.status.set(f"Template dan panduan tersimpan di {destination.parent}.")
            except (OSError, ValueError) as error:
                self.error(error)

    def add_league(self):
        leagues = self.project["leagues"]
        if len(leagues) >= 4:
            return self.error("Batas prototipe adalah empat liga.")
        leagues.append(new_league())
        self.rebuild(str(len(leagues) - 1))
        self.mark()

    def add_team(self):
        if self.selection is None:
            self.add_league()
        league = self.selection[0]
        all_teams = [t for item in self.project["leagues"] for t in item["teams"]]
        if len(all_teams) >= 12:
            return self.error("Batas prototipe adalah 12 klub per file.")
        teams = self.project["leagues"][league]["teams"]
        ident = max((t["id"] for t in all_teams), default=0) + 1
        teams.append(new_team(ident))
        self.rebuild(f"{league}:{len(teams)-1}")
        self.mark()

    def delete(self):
        rec = self.record()
        if rec and messagebox.askyesno(TITLE, f'Hapus "{rec["name"]}" dari proyek?', parent=self.root):
            li, ti = self.selection
            if ti is None:
                del self.project["leagues"][li]
            else:
                del self.project["leagues"][li]["teams"][ti]
            self.rebuild()
            self.mark()

    def discard(self):
        return not self.dirty or messagebox.askyesno(TITLE, "Tinggalkan perubahan yang belum disimpan?", parent=self.root)

    def new_project(self):
        if self.discard():
            self.project, self.path = {"version": 1, "leagues": [new_league()]}, None
            self.dirty = False
            self.rebuild("0")
            self.status.set("Proyek baru.")

    def open(self):
        if not self.discard():
            return
        path = filedialog.askopenfilename(filetypes=PROJECT_TYPES, parent=self.root)
        if path:
            try:
                document = Path(path)
                if document.stat().st_size > 80 * 1024 * 1024:
                    raise ValueError("Ukuran proyek di luar batas.")
                data = json.loads(document.read_text(encoding="utf-8"))
                if data.get("version") != 1 or not isinstance(data["leagues"], list):
                    raise ValueError("Format proyek tidak didukung.")
                self.project, self.path, self.dirty = data, document, False
                self.rebuild()
                self.status.set(f"Proyek dibuka dari {document.name}.")
            except (OSError, ValueError, KeyError, TypeError) as error:
                self.error(error)

    def save(self):
        if self.path is None:
            path = filedialog.asksaveasfilename(initialfile="MyLeague.cyol.json",
                defaultextension=".cyol.json", filetypes=PROJECT_TYPES, parent=self.root)
            if not path:
                return
            self.path = Path(path)
        try:
            self.path.write_text(json.dumps(self.project, indent=2) + "\n", encoding="utf-8")
            self.dirty = False
            self.status.set(f"Proyek tersimpan di {self.path.name}.")
        except OSError as error:
            self.error(error)

    def export(self):
        path = filedialog.asksaveasfilename(initialfile="CustomLeagues.fnx",
            defaultextension=".fnx", filetypes=[("FootballNX", "*.fnx")], parent=self.root)
        if path:
            try:
                destination = Path(path).with_name("CustomLeagues.fnx")
                export_pack(self.project, destination)
                self.status.set(f"{destination} siap disalin ke pes21_nx.")
                messagebox.showinfo(TITLE, "CustomLeagues.fnx siap disalin ke folder pes21_nx.", parent=self.root)
            except (OSError, ValueError, KeyError, TypeError) as error:
                self.error(error)

    def close(self):
        if self.discard():
            self.root.destroy()

    def error(self, error):
        messagebox.showerror(TITLE, str(error), parent=self.root)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=TITLE)
    parser.add_argument("--demo", type=Path, help="Export two fictional clubs to this .fnx file.")
    args = parser.parse_args()
    if args.demo:
        export_pack(demo_project(), args.demo)
    else:
        window = tk.Tk()
        Editor(window)
        window.mainloop()
