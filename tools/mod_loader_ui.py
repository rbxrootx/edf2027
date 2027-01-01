"""Desktop mod loader for EDF2027. Run: python tools/mod_loader_ui.py"""

from __future__ import annotations

from datetime import datetime
from pathlib import Path
import queue
import subprocess
import sys
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from game_launch import launch_game
from mod_archive import export_mod_archive, install_mod_archive
from lan_session import (LanHostSession, join_command, lan_addresses, launch_lan_host,
                         parse_join_command)
from mod_loader_prefs import LoaderPreferences, load_preferences, preference_path, save_preferences
from mod_manager import Mod, combine_scripts, discover_mods, preview_assets, resolve_selected_mods, stage_mods


class ModLoader(tk.Toplevel):
    def __init__(self, parent: tk.Misc, game_root: Path | None = None,
                 preferences_file: Path | None = None) -> None:
        super().__init__(parent)
        self.title("EDF2027 Mod Loader")
        self.geometry("850x620")
        self.minsize(680, 480)
        self.preferences_file = preferences_file or preference_path()
        saved = load_preferences(self.preferences_file)
        self.game_var = tk.StringVar(value=str(game_root or saved.game_root))
        self.mods_var = tk.StringVar(value=saved.mods_folder)
        local = Path(__file__).resolve().parents[1] / "out/build/win-amd64-tracked-clang/edf2027.exe"
        self.exe_var = tk.StringVar(value=saved.executable or (str(local) if local.is_file() else ""))
        stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
        self.output_var = tk.StringVar(value=str(Path.home() / "AppData" / "Local" /
                                            "edf2027" / "mod_staging" / stamp))
        self.status_var = tk.StringVar(value="Choose your game folder and a mods folder.")
        self.mods: list[Mod] = []
        self.enabled: set[str] = set(saved.enabled)
        self.saved_order = saved.order
        self.busy = False
        self.lan_session: LanHostSession | None = None
        self._build()
        if self.mods_var.get() and Path(self.mods_var.get()).is_dir():
            self.scan()

    def _save_preferences(self) -> None:
        self.saved_order = tuple(mod.id for mod in self.mods)
        try:
            save_preferences(LoaderPreferences(
                self.game_var.get(), self.mods_var.get(), self.exe_var.get(),
                tuple(mod.id for mod in self.mods if mod.id in self.enabled),
                self.saved_order), self.preferences_file)
        except OSError as error:
            self.status_var.set(f"Could not save loader preferences: {error}")

    def _build(self) -> None:
        frame = ttk.Frame(self, padding=12)
        frame.pack(fill="both", expand=True)
        for row, (label, var, folder) in enumerate((
            ("Extracted game", self.game_var, True),
            ("Mods folder", self.mods_var, True),
            ("EDF2027 executable", self.exe_var, False),
            ("Fresh output folder", self.output_var, True),
        )):
            ttk.Label(frame, text=label).grid(row=row, column=0, sticky="w", pady=5)
            ttk.Entry(frame, textvariable=var).grid(row=row, column=1, sticky="ew", padx=8)
            ttk.Button(frame, text="Browse", command=lambda v=var, f=folder: self._browse(v, f)).grid(
                row=row, column=2)
        frame.columnconfigure(1, weight=1)
        catalog_actions = ttk.Frame(frame)
        catalog_actions.grid(row=4, column=0, sticky="w", pady=(12, 6))
        ttk.Button(catalog_actions, text="Scan mods", command=self.scan).pack(side="left")
        ttk.Button(catalog_actions, text="Import .zip", command=self.import_zip).pack(side="left", padx=(7, 0))
        ttk.Button(catalog_actions, text="Export .zip", command=self.export_zip).pack(side="left", padx=(7, 0))
        ttk.Label(frame, text="Double click a mod to enable it. Later mods win asset conflicts.").grid(
            row=4, column=1, sticky="w")
        self.tree = ttk.Treeview(frame, columns=("on", "id", "name", "version", "requires"),
                                 show="headings", selectmode="browse")
        for column, title, width in (("on", "On", 55), ("id", "ID", 150),
                                     ("name", "Name", 210), ("version", "Version", 75),
                                     ("requires", "Requires", 210)):
            self.tree.heading(column, text=title)
            self.tree.column(column, width=width, stretch=column in ("name", "requires"))
        self.tree.grid(row=5, column=0, columnspan=3, sticky="nsew")
        self.tree.bind("<Double-1>", self.toggle)
        frame.rowconfigure(5, weight=1)
        controls = ttk.Frame(frame)
        controls.grid(row=6, column=0, columnspan=3, sticky="ew", pady=10)
        for label, action in (("Enable / disable", self.toggle), ("Move up", lambda: self.move(-1)),
                              ("Move down", lambda: self.move(1)), ("Preview", self.preview),
                              ("Stage", lambda: self.run(False)),
                              ("Stage and launch", lambda: self.run(True))):
            ttk.Button(controls, text=label, command=action).pack(side="left", padx=(0, 7))
        lan_controls = ttk.Frame(frame)
        lan_controls.grid(row=7, column=0, columnspan=3, sticky="ew", pady=(0, 8))
        ttk.Button(lan_controls, text="Host LAN stream", command=lambda: self.run(True, lan=True)).pack(side="left")
        ttk.Button(lan_controls, text="Join LAN stream", command=self.join_lan).pack(side="left", padx=(8, 0))
        ttk.Button(lan_controls, text="Play online", command=lambda: self.run(True, online=True)).pack(
            side="left", padx=(14, 8))
        ttk.Label(lan_controls, text="Opens co-op in game   /   Separate screens").pack(side="left")
        ttk.Label(frame, textvariable=self.status_var, wraplength=760).grid(
            row=8, column=0, columnspan=3, sticky="w")

    def _browse(self, variable: tk.StringVar, folder: bool) -> None:
        if variable is self.output_var:
            parent = filedialog.askdirectory(title="Choose parent folder for fresh staging output")
            if parent:
                variable.set(str(Path(parent) / datetime.now().strftime("edf2027-%Y%m%d-%H%M%S")))
            return
        chosen = filedialog.askdirectory() if folder else filedialog.askopenfilename(
            filetypes=[("EDF2027 executable", "*.exe"), ("All files", "*")])
        if chosen:
            variable.set(chosen)
            if variable is self.mods_var:
                self.scan()
            else:
                self._save_preferences()

    def scan(self) -> None:
        if self.busy:
            return
        try:
            self.mods = discover_mods(Path(self.mods_var.get()))
            resolve_selected_mods(self.mods, [])  # check duplicate IDs before displaying
        except (OSError, ValueError) as error:
            messagebox.showerror("Cannot scan mods", str(error), parent=self)
            return
        order = {mod_id: index for index, mod_id in enumerate(self.saved_order)}
        self.mods.sort(key=lambda mod: order.get(mod.id, len(order)))
        self.enabled.intersection_update({mod.id for mod in self.mods})
        self.refresh()
        self._save_preferences()
        self.status_var.set(f"Found {len(self.mods)} mod packs")

    def import_zip(self) -> None:
        if self.busy:
            return
        folder = self.mods_var.get().strip()
        if not folder:
            messagebox.showerror("Choose mods folder", "Choose a mods folder before importing a ZIP.", parent=self)
            return
        chosen = filedialog.askopenfilename(title="Import EDF2027 mod pack",
                                            filetypes=[("Mod ZIP", "*.zip"), ("All files", "*")],
                                            parent=self)
        if not chosen:
            return
        self.busy = True
        self.status_var.set(f"Importing {Path(chosen).name}...")
        result: queue.Queue[tuple[Mod | None, str | None]] = queue.Queue(maxsize=1)

        def worker() -> None:
            try:
                result.put((install_mod_archive(Path(chosen), Path(folder)), None))
            except (OSError, ValueError, RuntimeError) as error:
                result.put((None, str(error)))

        def poll() -> None:
            if not self.winfo_exists():
                return
            try:
                mod, error = result.get_nowait()
            except queue.Empty:
                self.after(100, poll)
                return
            self.busy = False
            if error:
                self.status_var.set(f"Import failed: {error}")
                messagebox.showerror("Cannot import mod", error, parent=self)
                return
            self.scan()
            if not self.tree.exists(mod.id):
                self.status_var.set(f"Installed {mod.id}, but the mods folder could not be scanned.")
                return
            try:
                resolve_selected_mods(self.mods, [mod.id])
            except ValueError as dependency_error:
                self.status_var.set(f"Installed {mod.id}. {dependency_error}")
            else:
                self.enabled.add(mod.id)
                self.refresh()
                self._save_preferences()
                self.status_var.set(f"Installed and enabled {mod.id} from ZIP.")
            if self.tree.exists(mod.id):
                self.tree.selection_set(mod.id)
                self.tree.see(mod.id)

        threading.Thread(target=worker, daemon=True).start()
        self.after(100, poll)

    def export_zip(self) -> None:
        if self.busy:
            return
        selected = self.tree.selection()
        mod = next((item for item in self.mods if selected and item.id == selected[0]), None)
        if mod is None:
            messagebox.showinfo("Select a mod", "Select a mod pack to export.", parent=self)
            return
        chosen = filedialog.asksaveasfilename(title="Export EDF2027 mod pack",
                                              defaultextension=".zip", initialfile=f"{mod.id}.zip",
                                              filetypes=[("Mod ZIP", "*.zip")], parent=self)
        if not chosen:
            return
        self.busy = True
        self.status_var.set(f"Exporting {mod.id}...")
        result: queue.Queue[tuple[Path | None, str | None]] = queue.Queue(maxsize=1)

        def worker() -> None:
            try:
                result.put((export_mod_archive(mod, Path(chosen)), None))
            except (OSError, ValueError, RuntimeError) as error:
                result.put((None, str(error)))

        def poll() -> None:
            if not self.winfo_exists():
                return
            try:
                archive, error = result.get_nowait()
            except queue.Empty:
                self.after(100, poll)
                return
            self.busy = False
            if error:
                self.status_var.set(f"Export failed: {error}")
                messagebox.showerror("Cannot export mod", error, parent=self)
            else:
                self.status_var.set(f"Exported {mod.id} to {archive}")

        threading.Thread(target=worker, daemon=True).start()
        self.after(100, poll)

    def refresh(self) -> None:
        selected = self.tree.selection()
        self.tree.delete(*self.tree.get_children())
        try:
            effective = {mod.id for mod in resolve_selected_mods(
                self.mods, [mod.id for mod in self.mods if mod.id in self.enabled])}
        except ValueError:
            effective = self.enabled
        for mod in self.mods:
            self.tree.insert("", "end", iid=mod.id, values=(
                "On" if mod.id in self.enabled else "Auto" if mod.id in effective else "",
                mod.id, mod.name,
                mod.version, ", ".join(mod.requires)))
        if selected and self.tree.exists(selected[0]):
            self.tree.selection_set(selected[0])

    def toggle(self, _event: tk.Event | None = None) -> None:
        selected = self.tree.selection()
        if not selected:
            return
        mod_id = selected[0]
        try:
            effective = {mod.id for mod in resolve_selected_mods(self.mods, list(self.enabled))}
        except ValueError:
            effective = self.enabled
        if mod_id in effective:
            removed = {mod_id}
            while True:
                dependents = {mod.id for mod in self.mods if mod.id in self.enabled and
                              any(required in removed for required in mod.requires)}
                if dependents <= removed:
                    break
                removed.update(dependents)
            self.enabled.difference_update(removed)
        else:
            self.enabled.add(mod_id)
        self.refresh()
        self._save_preferences()

    def preview(self) -> None:
        try:
            ordered = resolve_selected_mods(
                self.mods, [mod.id for mod in self.mods if mod.id in self.enabled])
            if not ordered:
                raise ValueError("enable at least one mod")
            overrides, conflicts = preview_assets(ordered)
        except (OSError, ValueError) as error:
            messagebox.showerror("Cannot preview mods", str(error), parent=self)
            return
        report = ("Load order: " + " → ".join(mod.id for mod in ordered) +
                  f"\n\n{overrides} distinct asset overrides; {len(conflicts)} conflicts.\n" +
                  f"Full game copy will be staged at:\n{self.output_var.get()}")
        if conflicts:
            report += "\n\nLater pack wins for:\n" + "\n".join(conflicts[:25])
            if len(conflicts) > 25:
                report += f"\n...and {len(conflicts) - 25} more"
        messagebox.showinfo("Mod stage preview", report, parent=self)

    def join_lan(self) -> tk.Toplevel:
        window = tk.Toplevel(self)
        window.title("Join EDF2027 LAN stream")
        window.geometry("850x210")
        frame = ttk.Frame(window, padding=14)
        frame.pack(fill="both", expand=True)
        ttk.Label(frame, text="Paste the complete join command copied by the host.").pack(anchor="w")
        invitation = tk.StringVar()
        ttk.Entry(frame, textvariable=invitation, width=105).pack(fill="x", pady=(8, 12))
        options = ttk.Frame(frame)
        options.pack(fill="x")
        slot = tk.StringVar(value="0")
        ttk.Label(options, text="Controller slot").pack(side="left")
        ttk.Combobox(options, textvariable=slot, values=("0", "1", "2", "3"),
                     state="readonly", width=4).pack(side="left", padx=(7, 15))

        def paste() -> None:
            try:
                invitation.set(window.clipboard_get().strip())
            except tk.TclError:
                messagebox.showerror("Clipboard empty", "Copy the host's join command first.", parent=window)

        def join() -> None:
            try:
                details = parse_join_command(invitation.get())
                arguments = [sys.executable, str(Path(__file__).with_name("lan_client.py").resolve()),
                             details.host, "--token", details.token,
                             "--pad-port", str(details.pad_port),
                             "--video-port", str(details.video_port),
                             "--audio-port", str(details.audio_port), "--slot", slot.get()]
                subprocess.Popen(arguments)
            except (OSError, ValueError) as error:
                messagebox.showerror("Cannot join LAN game", str(error), parent=window)
                return
            self.status_var.set(f"Opened LAN guest client for {details.host}.")
            window.destroy()

        ttk.Button(options, text="Paste invite", command=paste).pack(side="left")
        ttk.Button(options, text="Join", command=join).pack(side="right")
        ttk.Label(frame, text="The invitation is used for this session only and is not saved.").pack(
            anchor="w", pady=(12, 0))
        return window

    def show_lan_invite(self, session: LanHostSession) -> tk.Toplevel:
        window = tk.Toplevel(self)
        window.title("EDF2027 LAN host invite")
        window.geometry("850x245")
        frame = ttk.Frame(window, padding=14)
        frame.pack(fill="both", expand=True)
        ttk.Label(frame, text="Give this invitation to player 2. Choose the IP address they can reach.").pack(anchor="w")
        addresses = lan_addresses()
        address = tk.StringVar(value=addresses[0])
        row = ttk.Frame(frame)
        row.pack(fill="x", pady=(10, 8))
        ttk.Label(row, text="Host IPv4").pack(side="left")
        ttk.Combobox(row, textvariable=address, values=addresses, width=22,
                     state="normal").pack(side="left", padx=(8, 0))
        if addresses == ("127.0.0.1",):
            ttk.Label(row, text="Enter this PC's LAN IP; 127.0.0.1 only works on this PC.").pack(
                side="left", padx=(10, 0))
        invite = tk.StringVar()
        problem = tk.StringVar()
        ttk.Label(frame, text="Guest join command").pack(anchor="w")
        ttk.Entry(frame, textvariable=invite, state="readonly").pack(fill="x", pady=(4, 8))
        ttk.Label(frame, textvariable=problem).pack(anchor="w")

        def update(*_unused) -> None:
            try:
                invite.set(join_command(address.get().strip(), session.token, session.pad_port,
                                        session.video_port, session.audio_port))
                problem.set("")
            except ValueError:
                invite.set("")
                problem.set("Enter a valid IPv4 address for the host.")

        def copy() -> None:
            if not invite.get():
                messagebox.showerror("Invalid host address", problem.get(), parent=window)
                return
            window.clipboard_clear()
            window.clipboard_append(invite.get())
            self.status_var.set("LAN join command copied to clipboard for " + address.get().strip() + ".")

        address.trace_add("write", update)
        update()
        buttons = ttk.Frame(frame)
        buttons.pack(fill="x", pady=(10, 0))
        ttk.Button(buttons, text="Copy invite", command=copy).pack(side="left")
        ttk.Button(buttons, text="Close", command=window.destroy).pack(side="right")
        copy()
        return window

    def move(self, direction: int) -> None:
        selected = self.tree.selection()
        if not selected:
            return
        index = next((i for i, mod in enumerate(self.mods) if mod.id == selected[0]), -1)
        other = index + direction
        if index < 0 or not 0 <= other < len(self.mods):
            return
        self.mods[index], self.mods[other] = self.mods[other], self.mods[index]
        self.refresh()
        self._save_preferences()

    def run(self, launch: bool, lan: bool = False, online: bool = False) -> None:
        if self.busy:
            return
        if lan and self.lan_session and self.lan_session.process.poll() is None:
            self.show_lan_invite(self.lan_session)
            return
        game, output = Path(self.game_var.get()), Path(self.output_var.get())
        selected_ids = [mod.id for mod in self.mods if mod.id in self.enabled]
        if not selected_ids and not (lan or online):
            messagebox.showerror("No mods selected", "Enable at least one mod.", parent=self)
            return
        if (lan or online) and not selected_ids and not (game / "default.xex").is_file():
            messagebox.showerror("No game files", "Choose an extracted game folder with default.xex.", parent=self)
            return
        exe = Path(self.exe_var.get()) if self.exe_var.get() else None
        if launch and (exe is None or not exe.is_file()):
            messagebox.showerror("No game executable", "Choose edf2027.exe before launching.", parent=self)
            return
        try:
            ordered = resolve_selected_mods(self.mods, selected_ids)
            startup = combine_scripts(ordered, "startup")
            mission = combine_scripts(ordered, "mission")
        except (OSError, ValueError) as error:
            messagebox.showerror("Cannot load mods", str(error), parent=self)
            return
        self._save_preferences()
        self.busy = True
        self.status_var.set("Preparing the host and selected mods. This may take several minutes...")

        def worker() -> None:
            try:
                if ordered:
                    originals, overrides, conflicts = stage_mods(game, ordered, output)
                    data_root = output
                else:
                    originals, overrides, conflicts = 0, 0, []
                    data_root = game
                session = None
                if launch:
                    paths = {"game_data_root": data_root}
                    for name, script in (("startup", startup), ("mission", mission)):
                        if script:
                            path = output.with_name(output.name + f".{name}.cfg")
                            path.write_text(script, encoding="utf-8")
                            flag = "edf_exec" if name == "startup" else "edf_exec_mission"
                            paths[flag] = path
                    if lan:
                        session = launch_lan_host(exe, paths)
                    elif online:
                        from online_coop import launch_online
                        launch_online(exe, paths, ordered)
                    else:
                        from mod_manager import content_digest
                        launch_game(exe, paths, environment={"EDF_COOP_CONTENT": content_digest(ordered)})
                message = (f"{'Launched' if launch else 'Staged'} {len(ordered)} mods; "
                           f"{originals} game files, {overrides} overrides, {len(conflicts)} conflicts. "
                           f"Game files: {data_root}")
                self.after(0, lambda session=session: self._finish(message, None, session))
            except (OSError, ValueError) as error:
                self.after(0, lambda error=error: self._finish("", str(error), None))

        threading.Thread(target=worker, daemon=True).start()

    def _finish(self, message: str, error: str | None, session: LanHostSession | None) -> None:
        self.busy = False
        if error:
            self.status_var.set(f"Failed: {error}")
            messagebox.showerror("Mod loading failed", error, parent=self)
        else:
            self.status_var.set(message)
            if session:
                self.lan_session = session
                self.show_lan_invite(session)
                def watch() -> None:
                    session.process.wait()
                    session.stop_streams()
                    try:
                        self.after(0, lambda: self.status_var.set("LAN session ended; video and audio hosts stopped."))
                    except RuntimeError:
                        pass

                threading.Thread(target=watch, daemon=False).start()


if __name__ == "__main__":
    app = tk.Tk()
    app.withdraw()
    loader = ModLoader(app)
    loader.protocol("WM_DELETE_WINDOW", app.destroy)
    app.mainloop()
