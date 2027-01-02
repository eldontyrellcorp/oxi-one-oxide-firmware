#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""OXIDE Installer: installs OXIDE firmware releases on an OXI ONE (MK1).

Run with no arguments for the window. Command line (for scripts and tests):
  oxide_installer.py --list              list the releases on GitHub
  oxide_installer.py --check FILE        check a .syx/.bin without uploading
  oxide_installer.py --cli [FILE]        install FILE, or the latest release
  oxide_installer.py --cli-bt            install the latest release's Bluetooth chip updater
  oxide_installer.py --check-bt ZIP      check a OXIDE-BT-chip zip without uploading
"""
import os
import queue
import shutil
import sys
import tempfile
import threading
import time
import webbrowser

import oxide_core as core

APP = "OXIDE Installer"
VERSION = "1.2"
REPO_URL = f"https://github.com/{core.REPO}"

BG, CARD, FG, MUTED = "#15161a", "#1f2127", "#eceef2", "#8b909c"
ACCENT, OK, WARN, BAD = "#ff6a2b", "#3ecf8e", "#f5b740", "#ef5b5b"


def cli(argv):
    if argv[0] == "--list":
        for r in core.list_releases():
            print(r["tag"], r["date"], r["name"], "(syx)" if r.get("syx") else "(bin)")
        return 0
    if argv[0] == "--backup" and len(argv) > 1:
        n = core.backup_projects(argv[1], progress=lambda d, t: print(f"\r{d}/{t}", end="", flush=True))
        print(f"\nSaved {n} project(s) to {argv[1]}")
        return 0
    if argv[0] == "--restore" and len(argv) > 1:
        projects = core.load_backup(argv[1])
        link = core.open_app_link()
        have = {p["slot"]: p["name"] for p in core.list_projects(link)}
        for p in projects:
            old = f"   (replaces {have[p['slot']]!r})" if p["slot"] in have else ""
            print(f"  slot {p['slot'] + 1:2d}: {p['name']}{old}")
        if "--yes" not in argv and input("Restore these projects? [y/N] ").strip().lower() != "y":
            link.close()
            return 1
        n = core.restore_projects(projects, link, progress=lambda d, t: print(f"\r{d}/{t}", end="", flush=True),
                                  waiting=lambda: print("\nwaiting: the OXI ONE limits how often it erases"))
        print(f"\nRestored {n} project(s). On the OXI ONE, switch Config > BACKUP off and load a project.")
        return 0
    if argv[0] == "--check":
        msgs = core.load_messages(argv[1])
        print(f"OK: {len(msgs) - 1} pages")
        return 0
    if argv[0] == "--check-bt":
        name, data = core.bt_from_zip(argv[1])
        p = os.path.join(tempfile.mkdtemp(prefix="oxide-"), "bt.syx")
        open(p, "wb").write(data)
        print(f"OK: {name}, {len(core.load_messages(p)) - 1} pages")
        return 0
    if argv[0] in ("--cli", "--cli-bt"):
        tmp = tempfile.mkdtemp(prefix="oxide-")
        try:
            if argv[0] == "--cli-bt":
                rel = next((r for r in core.list_releases() if r.get("bt")), None)
                if rel is None:
                    raise core.InstallError("no release has Bluetooth chip firmware")
                print("Downloading the Bluetooth chip updater from", rel["name"])
                _, msgs, note = core.fetch_bt_chip(rel, tmp)
                print(note)
                print("This replaces OXI's own Bluetooth firmware. Afterwards the unit shows DONE:"
                      " press Shift to return to bootloader mode, then install OXIDE.")
            elif len(argv) > 1:
                msgs = core.load_messages(argv[1])
            else:
                rel = core.list_releases()[0]
                print("Downloading", rel["name"])
                _, msgs, note = core.fetch_firmware(rel, tmp)
                print(note)
            print("Waiting for the OXI ONE in bootloader mode (hold Mute while switching on)...")
            import time
            while not core.bootloader_present():
                time.sleep(1)
            core.upload(msgs, lambda n, t: print(f"\rpage {n}/{t}", end="", flush=True))
            print("\nDone. The OXI ONE restarts with the new firmware.")
            return 0
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    print(__doc__)
    return 2


class App:
    def __init__(self, tk, ttk, messagebox, filedialog):
        self.tk, self.ttk, self.mb, self.fd = tk, ttk, messagebox, filedialog
        self.root = tk.Tk()
        self.root.title(APP)
        self.root.configure(bg=BG)
        self.root.geometry("760x820")
        self.root.minsize(680, 760)
        self.q = queue.Queue()
        self.tmp = tempfile.mkdtemp(prefix="oxide-")
        self.releases = []
        self.msgs = None          # verified messages of the chosen firmware
        self.fw_label = ""
        self.kind = "fw"          # "fw" = OXIDE, "bt" = Bluetooth chip updater
        self.device = False
        self.busy = False
        self.cancel = threading.Event()
        self.problem = core.midi_support_problem()
        self._style()
        self._build()
        self.root.protocol("WM_DELETE_WINDOW", self._close)
        self.root.after(100, self._pump)
        self.root.after(300, self._poll_device)
        self.refresh()

    # ---- look
    def _style(self):
        s = self.ttk.Style()
        s.theme_use("clam")
        s.configure(".", background=BG, foreground=FG, fieldbackground=CARD, bordercolor=CARD, lightcolor=CARD, darkcolor=CARD)
        s.configure("Card.TFrame", background=CARD)
        s.configure("TLabel", background=BG, foreground=FG)
        s.configure("Card.TLabel", background=CARD, foreground=FG)
        s.configure("Muted.TLabel", background=CARD, foreground=MUTED)
        s.configure("Head.TLabel", background=CARD, foreground=ACCENT, font=("TkDefaultFont", 9, "bold"))
        s.configure("Title.TLabel", background=BG, foreground=FG, font=("TkDefaultFont", 22, "bold"))
        s.configure("Sub.TLabel", background=BG, foreground=MUTED)
        s.configure("TButton", background="#2b2e36", foreground=FG, padding=(14, 8), borderwidth=0, focuscolor="#2b2e36")
        s.map("TButton", background=[("active", "#383c47"), ("disabled", "#23252b")], foreground=[("disabled", "#5c606b")])
        s.configure("Accent.TButton", background=ACCENT, foreground="#1a0d05", font=("TkDefaultFont", 11, "bold"), padding=(18, 12))
        s.map("Accent.TButton", background=[("active", "#ff8450"), ("disabled", "#4a2c1d")], foreground=[("disabled", "#8a6a58")])
        s.configure("TCombobox", arrowcolor=FG, padding=6)
        s.map("TCombobox", fieldbackground=[("readonly", "#2b2e36")], foreground=[("readonly", FG)], selectbackground=[("readonly", "#2b2e36")])
        s.configure("Horizontal.TProgressbar", troughcolor="#2b2e36", background=ACCENT, bordercolor=CARD, lightcolor=ACCENT, darkcolor=ACCENT, thickness=14)
        self.root.option_add("*TCombobox*Listbox.background", "#2b2e36")
        self.root.option_add("*TCombobox*Listbox.foreground", FG)

    def _card(self, parent, title):
        outer = self.ttk.Frame(parent, style="Card.TFrame", padding=16)
        outer.pack(fill="x", pady=(0, 12))
        self.ttk.Label(outer, text=title.upper(), style="Head.TLabel").pack(anchor="w", pady=(0, 8))
        return outer

    def _text(self, parent, height):
        t = self.tk.Text(parent, height=height, bg="#17181c", fg=FG, relief="flat", wrap="word", padx=10, pady=8,
                         insertbackground=FG, highlightthickness=0, font=("TkFixedFont", 9), state="disabled")
        return t

    def _build(self):
        tk, ttk = self.tk, self.ttk
        wrap = ttk.Frame(self.root, padding=(24, 20, 24, 12))
        wrap.pack(fill="both", expand=True)
        head = ttk.Frame(wrap)
        head.pack(fill="x", pady=(0, 14))
        ttk.Label(head, text="OXIDE", style="Title.TLabel").pack(side="left")
        ttk.Label(head, text="  firmware installer for the OXI ONE MK1", style="Sub.TLabel").pack(side="left", pady=(10, 0))

        c1 = self._card(wrap, "1  Firmware")
        row = ttk.Frame(c1, style="Card.TFrame")
        row.pack(fill="x")
        self.combo = ttk.Combobox(row, state="readonly", width=34)
        self.combo.pack(side="left")
        self.combo.bind("<<ComboboxSelected>>", lambda e: self._select())
        ttk.Button(row, text="Check again", command=self.refresh).pack(side="left", padx=8)
        ttk.Button(row, text="Use a file...", command=self._pick_file).pack(side="left")
        self.bt_btn = ttk.Button(row, text="Bluetooth chip...", command=self._pick_bt, state="disabled")
        self.bt_btn.pack(side="left", padx=8)
        self.fw_status = ttk.Label(c1, text="", style="Muted.TLabel")
        self.fw_status.pack(anchor="w", pady=(8, 4))
        self.notes = self._text(c1, 4)
        self.notes.pack(fill="x")

        c2 = self._card(wrap, "2  Your OXI ONE")
        steps = ("Switch the OXI ONE off, and connect it to this computer with a USB data cable.\n"
                 "Hold the MUTE button and switch it on. The screen stays blank.\n"
                 "Wait for the status below to turn green.")
        ttk.Label(c2, text=steps, style="Card.TLabel", justify="left").pack(anchor="w")
        row = ttk.Frame(c2, style="Card.TFrame")
        row.pack(fill="x", pady=(10, 0))
        self.dot = tk.Canvas(row, width=14, height=14, bg=CARD, highlightthickness=0)
        self.dot.pack(side="left")
        self.dot_id = self.dot.create_oval(2, 2, 12, 12, fill=BAD, outline="")
        self.dev_status = ttk.Label(row, text="Not found: waiting for bootloader mode", style="Card.TLabel")
        self.dev_status.pack(side="left", padx=8)

        c3 = self._card(wrap, "3  Install")
        row = ttk.Frame(c3, style="Card.TFrame")
        row.pack(fill="x")
        self.install_btn = ttk.Button(row, text="Install on my OXI ONE", style="Accent.TButton", command=self._install, state="disabled")
        self.install_btn.pack(side="left")
        self.cancel_btn = ttk.Button(row, text="Cancel", command=self.cancel.set, state="disabled")
        self.cancel_btn.pack(side="left", padx=8)
        self.bar = ttk.Progressbar(c3, maximum=100)
        self.bar.pack(fill="x", pady=(12, 6))
        self.msg = ttk.Label(c3, text="", style="Card.TLabel", wraplength=640, justify="left")
        self.msg.pack(anchor="w")

        c4 = self._card(wrap, "Your projects (optional)")
        ttk.Label(c4, text="With OXIDE running (not in bootloader mode), sequencer stopped, switch on Config > BACKUP.",
                  style="Card.TLabel", justify="left", wraplength=640).pack(anchor="w")
        row = ttk.Frame(c4, style="Card.TFrame")
        row.pack(fill="x", pady=(8, 0))
        self.backup_btn = ttk.Button(row, text="Back up...", command=self._backup)
        self.backup_btn.pack(side="left")
        self.restore_btn = ttk.Button(row, text="Restore...", command=self._restore)
        self.restore_btn.pack(side="left", padx=8)

        foot = ttk.Frame(wrap)
        foot.pack(fill="x", side="bottom")
        link = ttk.Label(foot, text="Unofficial community firmware, not made by OXI Instruments. Project page", style="Sub.TLabel", cursor="hand2")
        link.pack(side="left")
        link.bind("<Button-1>", lambda e: webbrowser.open(REPO_URL))
        ttk.Label(foot, text=f"{APP} {VERSION}", style="Sub.TLabel").pack(side="right")

    # ---- helpers
    def _set_text(self, widget, text):
        widget.configure(state="normal")
        widget.delete("1.0", "end")
        widget.insert("1.0", text)
        widget.configure(state="disabled")

    def _say(self, text, color=FG):
        self.msg.configure(text=text, foreground=color)

    def _update_buttons(self):
        ready = self.msgs is not None and self.device and not self.busy and not self.problem
        self.install_btn.configure(state="normal" if ready else "disabled")
        self.cancel_btn.configure(state="normal" if self.busy else "disabled")
        self.combo.configure(state="disabled" if self.busy else "readonly")
        for b in (self.backup_btn, self.restore_btn):
            b.configure(state="disabled" if self.busy else "normal")

    # ---- worker plumbing: threads post (kind, payload) tuples
    def _post(self, kind, *payload):
        self.q.put((kind, payload))

    def _pump(self):
        try:
            while True:
                kind, p = self.q.get_nowait()
                getattr(self, "_on_" + kind)(*p)
        except queue.Empty:
            pass
        self.root.after(100, self._pump)

    def _poll_device(self):
        if not self.busy:
            threading.Thread(target=lambda: self._post("device", core.bootloader_present()), daemon=True).start()
        self.root.after(1000, self._poll_device)

    # ---- releases
    def refresh(self):
        self.msgs = None
        self.fw_status.configure(text="Looking for releases on GitHub...", foreground=MUTED)
        self._update_buttons()

        def work():
            try:
                self._post("releases", core.list_releases())
            except core.InstallError as e:
                self._post("fw_error", str(e))
        threading.Thread(target=work, daemon=True).start()

    def _on_releases(self, rels):
        self.releases = rels
        if not rels:
            self._on_fw_error("No release with a firmware file was found.")
            return
        self.combo.configure(values=[self._rel_label(r, i == 0) for i, r in enumerate(rels)])
        self.combo.current(0)
        self._select()

    @staticmethod
    def _plain(md):
        import re
        md = re.sub(r"^#+\s*", "", md.strip(), flags=re.M)
        return re.sub(r"[*`]", "", md)

    @staticmethod
    def _rel_label(r, latest):
        return f"{r['name']}  ({r['date']})" + ("  - latest" if latest else "") + ("  - pre-release" if r["prerelease"] else "")

    def _select(self):
        r = self.releases[self.combo.current()]
        self.msgs = None
        self.kind = "fw"
        self.bt_btn.configure(state="normal" if r.get("bt") else "disabled")
        self._set_text(self.notes, self._plain(r["notes"]) or "(no release notes)")
        self.fw_status.configure(text=f"Downloading {r['name']}...", foreground=MUTED)
        self.bar.configure(value=0)
        self._update_buttons()

        def work():
            try:
                _, msgs, note = core.fetch_firmware(r, self.tmp, lambda d, t: self._post("progress", 100 * d / t))
                self._post("fw_ready", r["name"], msgs, note)
            except core.InstallError as e:
                self._post("fw_error", str(e))
        threading.Thread(target=work, daemon=True).start()

    def _on_fw_ready(self, name, msgs, note):
        self.msgs, self.fw_label = msgs, name
        self.bar.configure(value=0)
        self.fw_status.configure(text=f"{name}: ready ({len(msgs) - 1} pages, {note})", foreground=OK)
        self._update_buttons()

    def _on_fw_error(self, text):
        self.msgs = None
        self.fw_status.configure(text=text, foreground=BAD)
        self._update_buttons()

    def _pick_bt(self):
        r = self.releases[self.combo.current()]
        if not self.mb.askokcancel(
                APP,
                "Optional: Bluetooth MIDI for OXIDE.\n\n"
                "This loads the updater for the OXI ONE's Bluetooth chip. It REPLACES OXI's own Bluetooth "
                "firmware with an open BLE-MIDI one (a device named \"OXI ONE Custom\", no pairing). "
                "Going back means reinstalling the official firmware, which is untested.\n\n"
                "Steps: install this, wait for DONE on the OXI ONE, press Shift to return to bootloader "
                "mode, then install OXIDE as usual.\n\nContinue?", icon="warning"):
            return
        self.msgs = None
        self.kind = "bt"
        self.fw_status.configure(text=f"Downloading the Bluetooth chip updater of {r['name']}...", foreground=MUTED)
        self._update_buttons()

        def work():
            try:
                name, msgs, note = core.fetch_bt_chip(r, self.tmp, lambda d, t: self._post("progress", 100 * d / t))
                self._post("fw_ready", "Bluetooth chip updater", msgs, note)
            except core.InstallError as e:
                self._post("fw_error", str(e))
        threading.Thread(target=work, daemon=True).start()

    def _pick_file(self):
        self.kind = "fw"
        path = self.fd.askopenfilename(title="OXI ONE firmware", filetypes=[("OXI ONE firmware", "*.syx *.bin"), ("All files", "*.*")])
        if not path:
            return
        try:
            self.msgs = core.load_messages(path)
        except (core.InstallError, OSError) as e:
            self._on_fw_error(str(e))
            return
        self.fw_label = os.path.basename(path)
        self._set_text(self.notes, "A file you chose yourself. Only install firmware you trust.")
        self.fw_status.configure(text=f"{self.fw_label}: ready ({len(self.msgs) - 1} pages)", foreground=WARN)
        self._update_buttons()

    # ---- device
    def _on_device(self, present):
        self.device = present
        if self.problem:
            text, color = self.problem, BAD
        elif present:
            text, color = "OXI ONE found in bootloader mode: ready", OK
        else:
            text, color = "Not found: waiting for bootloader mode", BAD
        self.dot.itemconfigure(self.dot_id, fill=color)
        self.dev_status.configure(text=text)
        if not self.busy:
            self._update_buttons()

    # ---- projects
    def _project_job(self, text, job):
        """Run job() in the background; it returns the sentence to show when done."""
        self.busy = True
        self.cancel.clear()
        self.bar.configure(value=0)
        self._say(text, FG)
        self._update_buttons()

        def work():
            try:
                self._post("projects_done", job(), None)
            except core.InstallError as e:
                self._post("projects_done", None, str(e))
            except Exception as e:  # MIDI library or OS errors
                self._post("projects_done", None, f"{type(e).__name__}: {e}")
        threading.Thread(target=work, daemon=True).start()

    def _on_projects_done(self, text, error):
        self.busy = False
        if error is None:
            self._say(text, OK)
        else:
            self._say(f"Not finished: {error}.", BAD)
        self._update_buttons()

    def _share(self, done, total):
        self._post("share", 100 * done / total)

    def _on_share(self, pct):
        self.bar.configure(value=pct)

    def _backup(self):
        path = self.fd.asksaveasfilename(title="Save the backup", defaultextension=".oxbackup",
                                         initialfile=time.strftime("oxide-%Y-%m-%d.oxbackup"),
                                         filetypes=[("OXIDE backup", "*.oxbackup"), ("All files", "*.*")])
        if path:
            self._project_job("Backing up your projects...", lambda: "Saved {} project(s) to {}.".format(
                core.backup_projects(path, progress=self._share, cancel=self.cancel), path))

    def _restore(self):
        path = self.fd.askopenfilename(title="Restore from a backup", filetypes=[("OXIDE backup", "*.oxbackup"), ("All files", "*.*")])
        if not path:
            return
        try:
            projects = core.load_backup(path)
        except (core.InstallError, OSError) as e:
            self._say(f"Not restored: {e}.", BAD)
            return
        lines = "\n".join(f"  slot {p['slot'] + 1}: {p['name']}" for p in projects)
        if not self.mb.askokcancel(APP, f"Restoring writes these projects to your OXI ONE and REPLACES whatever "
                                        f"is saved in those slots:\n\n{lines}\n\nContinue?", icon="warning"):
            return
        self._project_job("Restoring your projects. Do not unplug the OXI ONE.", lambda: "Restored {} project(s). Switch Config > BACKUP off, then load a project.".format(
            core.restore_projects(projects, progress=self._share, cancel=self.cancel,
                                  waiting=lambda: self._post("waiting"))))

    def _on_waiting(self):
        self._say("Waiting a moment: the OXI ONE limits how often it erases...", WARN)

    # ---- install
    def _install(self):
        bt = self.kind == "bt"
        if not self.mb.askokcancel(
                APP,
                (f"Install the Bluetooth chip updater on your OXI ONE?\n\n"
                 "It writes the Bluetooth chip, then the OXI ONE shows DONE. Press Shift to go back to "
                 "bootloader mode and install OXIDE. Do not unplug it before that."
                 if bt else f"Install {self.fw_label} on your OXI ONE?\n\n"
                "This replaces the firmware that is on it now (the OXI ONE's own bootloader is not touched). "
                "Do not unplug it until it says Done. To go back, install the official update with the OXI app."),
                icon="warning"):
            return
        self.busy = True
        self.cancel.clear()
        self.bar.configure(value=0)
        self._say("Installing...", FG)
        self._update_buttons()
        msgs = self.msgs

        def work():
            try:
                core.upload(msgs, lambda n, t: self._post("progress", 100 * n / t), self.cancel)
                self._post("done", None)
            except core.InstallError as e:
                self._post("done", str(e))
            except Exception as e:  # MIDI library or OS errors
                self._post("done", f"{type(e).__name__}: {e}")
        threading.Thread(target=work, daemon=True).start()

    def _on_progress(self, pct):
        self.bar.configure(value=pct)
        if self.busy:
            self._say(f"Installing... {pct:.0f} %. Do not unplug the OXI ONE.", FG)

    def _on_done(self, error):
        self.busy = False
        self.device = False
        if error is None:
            self.bar.configure(value=100)
            if self.kind == "bt":
                self._say("Done. The OXI ONE now runs the Bluetooth chip updater: wait for DONE on its screen, "
                          "press Shift to return to bootloader mode, then choose an OXIDE release and install it.", OK)
            else:
                self._say("Done. The OXI ONE restarts with the new firmware.", OK)
        else:
            self._say(f"Not installed: {error}. Put the OXI ONE back in bootloader mode (hold Mute while switching on) and try again.", BAD)
        self._update_buttons()

    def _close(self):
        if self.busy and not self.mb.askyesno(APP, "An installation is running. Cancel it and quit?"):
            return
        self.cancel.set()
        shutil.rmtree(self.tmp, ignore_errors=True)
        self.root.destroy()

    def run(self):
        self.root.mainloop()


def main():
    if len(sys.argv) > 1:
        try:
            sys.exit(cli(sys.argv[1:]))
        except (core.InstallError, OSError) as e:
            sys.exit(f"error: {e}")
    try:
        import tkinter as tk
        from tkinter import ttk, messagebox, filedialog
    except ImportError:
        sys.exit("This needs Tk (on Linux: sudo apt install python3-tk). Or use --cli.")
    App(tk, ttk, messagebox, filedialog).run()


if __name__ == "__main__":
    main()
