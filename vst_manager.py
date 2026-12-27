"""VST Manager (Windows, Python 3.9+, no extra packages). Run: python vst_manager.py"""
import os, json, csv, shutil, time, threading, ctypes, webbrowser, subprocess, urllib.parse
import tkinter as tk
from tkinter import ttk, filedialog, messagebox, simpledialog

DB = os.path.join(os.path.expanduser("~"), "vst_manager_db.json")
REAPER = os.path.join(os.environ.get("APPDATA", ""), "REAPER")
COLS = ("name", "category", "vendor", "version", "licence", "best_for", "path")
SKIP = {"windows", "$recycle.bin", "system volume information"}

# First match wins. Matched against the file name.
RULES = [
    ("Limiter", "limit maximizer maximiser"),
    ("Compressor", "comp 1176 la-2a la2a la-3a 76 fairchild distressor vca"),
    ("EQ", "eq pultec equal massive passive"),
    ("Reverb", "verb room plate hall spring"),
    ("Delay", "delay echo"),
    ("Saturation", "satur tape tube preamp drive distort clip"),
    ("Amp Sim", "amp cab guitar bass"),
    ("De-esser", "deess de-ess"),
    ("Gate", "gate expander"),
    ("Modulation", "chorus flang phas trem"),
    ("Pitch", "pitch tune autotune"),
    ("Meter", "meter analy scope loudness"),
    ("Channel Strip", "channel strip console"),
    ("Instrument", "synth piano drum sampler kontakt organ"),
]

def version_info(path):
    """Return (vendor, version) from the Windows file properties."""
    try:
        v = ctypes.windll.version
        size = v.GetFileVersionInfoSizeW(path, None)
        if not size:
            return "", ""
        buf = ctypes.create_string_buffer(size)
        v.GetFileVersionInfoW(path, 0, size, buf)
        ptr, n = ctypes.c_void_p(), ctypes.c_uint()
        def query(key):
            ok = v.VerQueryValueW(buf, key, ctypes.byref(ptr), ctypes.byref(n))
            return ok and n.value
        if not query("\\VarFileInfo\\Translation"):
            return "", ""
        lang, page = (ctypes.c_ushort * 2).from_address(ptr.value)
        out = []
        for field in ("CompanyName", "FileVersion"):
            key = f"\\StringFileInfo\\{lang:04x}{page:04x}\\{field}"
            out.append(ctypes.wstring_at(ptr.value).strip() if query(key) else "")
        return tuple(out)
    except Exception:
        return "", ""

def is_vst2(path):
    try:
        if os.path.getsize(path) > 300_000_000:
            return False
        with open(path, "rb") as f:
            data = f.read()
        return b"VSTPluginMain" in data
    except OSError:
        return False

def guess(name):
    low = name.lower()
    for cat, words in RULES:
        if any(w in low for w in words.split()):
            return cat
    return "Unsorted"

def inspect(path):
    name = os.path.splitext(os.path.basename(path))[0]
    binary, cat = path, ""
    if os.path.isdir(path):  # VST3 bundle
        inner = os.path.join(path, "Contents", "x86_64-win", os.path.basename(path))
        binary = inner
        try:
            with open(os.path.join(path, "Contents", "Resources", "moduleinfo.json"),
                      encoding="utf-8") as f:
                text = f.read()
            for tag, c in (("Instrument", "Instrument"), ("Dynamics", ""), ("EQ", "EQ"),
                           ("Reverb", "Reverb"), ("Delay", "Delay"), ("Distortion", "Saturation"),
                           ("Modulation", "Modulation"), ("Analyzer", "Meter")):
                if f'"{tag}"' in text:
                    cat = c
                    break
        except OSError:
            pass
    vendor, version = version_info(binary)
    return dict(name=name, category=cat or guess(name), vendor=vendor, version=version,
                licence="Unknown", best_for="", path=path)

def find_plugins(root, progress):
    for folder, dirs, files in os.walk(root):
        progress(folder)
        bundles = [d for d in dirs if d.lower().endswith(".vst3")]
        dirs[:] = [d for d in dirs if d not in bundles and d.lower() not in SKIP]
        for d in bundles:
            yield os.path.join(folder, d)
        for f in files:
            p = os.path.join(folder, f)
            if f.lower().endswith(".vst3") or (f.lower().endswith(".dll") and is_vst2(p)):
                yield p

class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("VST Manager")
        self.geometry("1200x650")
        try:
            with open(DB, encoding="utf-8") as f:
                self.items = json.load(f)
        except (OSError, ValueError):
            self.items = {}
        bar = ttk.Frame(self)
        bar.pack(fill="x", padx=6, pady=6)
        for text, cmd in (("Scan drive/folder", self.scan), ("Mark Full", lambda: self.mark("Full")),
                          ("Mark Demo", lambda: self.mark("Demo")), ("Check update", self.update_web),
                          ("Tag in REAPER", self.tag_reaper), ("Export CSV", self.export),
                          ("Credits", self.credits)):
            ttk.Button(bar, text=text, command=cmd).pack(side="left", padx=2)
        self.query = tk.StringVar()
        self.query.trace_add("write", lambda *_: self.refresh())
        ttk.Entry(bar, textvariable=self.query, width=30).pack(side="right")
        ttk.Label(bar, text="Search (e.g. compressor vocal)").pack(side="right", padx=4)
        self.status = ttk.Label(self, text="Double-click a cell to edit it.")
        self.status.pack(side="bottom", anchor="w", padx=6)
        self.tree = ttk.Treeview(self, columns=COLS, show="headings")
        for c in COLS:
            self.tree.heading(c, text=c.replace("_", " ").title(), command=lambda c=c: self.refresh(c))
            self.tree.column(c, width=320 if c == "path" else 130)
        sb = ttk.Scrollbar(self, command=self.tree.yview)
        self.tree.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        self.tree.pack(fill="both", expand=True)
        self.tree.bind("<Double-1>", self.edit)
        self.sort = "name"
        self.refresh()

    def save(self):
        with open(DB + ".tmp", "w", encoding="utf-8") as f:
            json.dump(self.items, f, indent=1)
        os.replace(DB + ".tmp", DB)

    def refresh(self, sort=None):
        self.sort = sort or self.sort
        words = self.query.get().lower().split()
        self.tree.delete(*self.tree.get_children())
        for p, it in sorted(self.items.items(), key=lambda kv: kv[1][self.sort].lower()):
            if all(w in " ".join(it.values()).lower() for w in words):
                self.tree.insert("", "end", iid=p, values=[it[c] for c in COLS])

    def scan(self):
        root = filedialog.askdirectory(title="Pick a drive or folder")
        if not root:
            return
        found, state = [], {"folder": "", "done": False}
        def work():
            try:
                for p in find_plugins(os.path.normpath(root), lambda d: state.update(folder=d)):
                    found.append(inspect(p))
            finally:
                state["done"] = True
        def poll():
            if not state["done"]:
                self.status["text"] = f"{len(found)} found. Scanning {state['folder'][:120]}"
                self.after(300, poll)
                return
            for it in found:
                old = self.items.get(it["path"])
                if old:  # keep your edits, refresh the version
                    it.update({k: old[k] for k in ("name", "category", "licence", "best_for")})
                self.items[it["path"]] = it
            self.save()
            self.refresh()
            self.status["text"] = f"Scan finished: {len(found)} plugins."
        threading.Thread(target=work, daemon=True).start()
        poll()

    def edit(self, event):
        row, col = self.tree.identify_row(event.y), self.tree.identify_column(event.x)
        if not row or not col:
            return
        key = COLS[int(col[1:]) - 1]
        if key == "path":
            return
        val = simpledialog.askstring("Edit", key, initialvalue=self.items[row][key], parent=self)
        if val is not None:
            self.items[row][key] = val
            self.save()
            self.refresh()

    def mark(self, value):
        for p in self.tree.selection():
            self.items[p]["licence"] = value
        self.save()
        self.refresh()

    def update_web(self):
        for p in self.tree.selection()[:3]:
            it = self.items[p]
            q = f"{it['vendor']} {it['name']} latest version download"
            webbrowser.open("https://www.google.com/search?q=" + urllib.parse.quote(q))

    def tag_reaper(self):
        ini = os.path.join(REAPER, "reaper-fxtags.ini")
        running = subprocess.run(["tasklist"], capture_output=True, text=True,
                                 errors="ignore", stdin=subprocess.DEVNULL,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout.lower()
        if "reaper.exe" in running:
            return messagebox.showwarning("REAPER", "Close REAPER first.")
        if not os.path.isdir(REAPER):
            return messagebox.showerror("REAPER", "REAPER settings folder not found.")
        lines = []
        if os.path.exists(ini):
            shutil.copy(ini, f"{ini}.{time.strftime('%Y%m%d-%H%M%S')}.bak")
            with open(ini, encoding="utf-8", errors="surrogateescape") as f:
                lines = f.read().splitlines()
        if "[category]" not in lines:
            lines.append("[category]")
        start = lines.index("[category]") + 1
        end = next((i for i in range(start, len(lines)) if lines[i].startswith("[")), len(lines))
        tags = dict(l.split("=", 1) for l in lines[start:end] if "=" in l)
        for it in self.items.values():
            if it["category"] != "Unsorted":  # never overwrite existing REAPER tags
                tags.setdefault(os.path.basename(it["path"]), it["category"])
        lines[start:end] = [f"{k}={v}" for k, v in tags.items()]
        with open(ini, "w", encoding="utf-8", errors="surrogateescape") as f:
            f.write("\n".join(lines) + "\n")
        messagebox.showinfo("REAPER", "Categories added. A backup was made if the file existed.")

    def credits(self):
        messagebox.showinfo("Credits", "ONIT VST Manager\n\nCreated by ONIT\n"
                            "Code written with Claude (Anthropic)\n\n"
                            "Built with Python, Tkinter and PyInstaller")

    def export(self):
        out = filedialog.asksaveasfilename(defaultextension=".csv", filetypes=[("CSV", "*.csv")])
        if out:
            with open(out, "w", newline="", encoding="utf-8-sig") as f:
                w = csv.DictWriter(f, COLS)
                w.writeheader()
                w.writerows(self.items.values())

if __name__ == "__main__":
    App().mainloop()
