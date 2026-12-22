#!/usr/bin/env python3
"""
Scrcpy + Intel XeSS Native Linux Launcher (Zero Web Dependencies).
Controls the compiled C core (build/scrcpy_xess_core) for ADB USB detection,
scrcpy session/control sockets, Intel XeSS SDK probing, and live keymapping.
"""

import json
import os
import queue
import subprocess
import sys
import threading

try:
    import tkinter as tk
    from tkinter import filedialog, messagebox, simpledialog, ttk
except ImportError:
    sys.stderr.write(
        "ERROR: Python tkinter no esta instalado en este sistema.\n"
        "En Ubuntu/Debian: sudo apt install python3-tk\n"
        "En Fedora: sudo dnf install python3-tkinter\n"
        "En Arch: sudo pacman -S tk\n"
    )
    sys.exit(1)

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
CORE_BIN = os.path.join(BASE_DIR, "build", "scrcpy_xess_core")
CONFIG_PATH = os.path.join(BASE_DIR, "launcher_config.json")
DEFAULT_KEYMAP_PATH = os.path.join(BASE_DIR, "profiles", "default_keymap.json")
CODM_KEYMAP_PATH = os.path.join(BASE_DIR, "profiles", "codm_emulator.json")

BG = "#111419"
PANEL = "#181d24"
PANEL_ALT = "#1f2630"
BORDER = "#2c3542"
FG = "#e6edf3"
MUTED = "#8b949e"
ACCENT = "#00a8ff"
SUCCESS = "#2ea043"
WARN = "#d29922"
DANGER = "#f85149"


class ScrcpyXessLauncher:
    def __init__(self, root: tk.Tk):
        self.root = root
        self.root.title("Scrcpy + Intel XeSS Launcher (Nativo C/Linux)")
        self.root.geometry("1180x840")
        self.root.minsize(1020, 740)
        self.root.configure(bg=BG)

        self.scrcpy_dir = tk.StringVar(value="")
        self.xess_dir = tk.StringVar(value="")
        self.selected_device_label = tk.StringVar(value="")
        self.xess_preset = tk.StringVar(value="quality")
        self.frame_gen = tk.BooleanVar(value=True)
        self.fg_mult = tk.IntVar(value=4)
        self.fg_profile = tk.StringVar(value="codm")
        self.codm_mode = tk.StringVar(value="mp")
        self.control_mode = tk.StringVar(value="auto")
        self.pipeline_mode = tk.BooleanVar(value=True)
        self.max_size = tk.IntVar(value=1920)
        self.max_fps = tk.IntVar(value=60)
        self.bitrate = tk.IntVar(value=16)
        self.codec = tk.StringVar(value="h264")
        self.no_audio = tk.BooleanVar(value=False)
        self.turn_screen_off = tk.BooleanVar(value=False)
        self.stay_awake = tk.BooleanVar(value=True)
        self.orientation = tk.StringVar(value="landscape")
        self.active_tool = tk.StringVar(value="select")

        self.probe_result = {}
        self.devices = []
        self.session_proc = None
        self.diablo_watch_proc = None
        self.log_queue = queue.Queue()

        self.keymap_path = DEFAULT_KEYMAP_PATH
        self.bindings = []
        self.selected_idx = None
        self.drag_idx = None
        self.game_capture_active = False
        self.last_mouse_x = None
        self.last_mouse_y = None
        self.pressed_keys = set()

        self._setup_styles()
        self._load_saved_config()
        self._load_keymap_file(self.keymap_path)
        self._build_ui()
        self._ensure_c_core_ready()
        self._probe_folders()
        self._refresh_devices()
        self._poll_queues()

    def _setup_styles(self):
        style = ttk.Style()
        style.theme_use("clam")
        style.configure(".", background=PANEL, foreground=FG, fieldbackground=PANEL_ALT)
        style.configure("TFrame", background=BG)
        style.configure("Card.TFrame", background=PANEL, relief="flat")
        style.configure("TLabel", background=PANEL, foreground=FG, font=("Sans", 10))
        style.configure("Header.TLabel", background=PANEL, foreground=FG, font=("Sans", 11, "bold"))
        style.configure("Muted.TLabel", background=PANEL, foreground=MUTED, font=("Sans", 9))
        style.configure("TButton", background=PANEL_ALT, foreground=FG, borderwidth=1, focusthickness=0)
        style.map("TButton", background=[("active", "#2b3544")])
        style.configure("Accent.TButton", background=ACCENT, foreground="#0b0e12", font=("Sans", 10, "bold"))
        style.map("Accent.TButton", background=[("active", "#33bbff"), ("disabled", "#2a323d")])
        style.configure("Danger.TButton", background=DANGER, foreground="#ffffff", font=("Sans", 10, "bold"))
        style.configure("TCheckbutton", background=PANEL, foreground=FG)
        style.configure("TRadiobutton", background=PANEL, foreground=FG)
        style.configure("TCombobox", fieldbackground=PANEL_ALT, background=PANEL_ALT, foreground=FG, arrowcolor=FG)
        style.map(
            "TCombobox",
            fieldbackground=[("readonly", PANEL_ALT), ("disabled", "#141820")],
            foreground=[("readonly", FG), ("disabled", MUTED)],
            selectbackground=[("readonly", PANEL_ALT)],
            selectforeground=[("readonly", FG)],
        )
        self.root.option_add("*TCombobox*Listbox.background", PANEL_ALT)
        self.root.option_add("*TCombobox*Listbox.foreground", FG)
        self.root.option_add("*TCombobox*Listbox.selectBackground", ACCENT)
        self.root.option_add("*TCombobox*Listbox.selectForeground", "#0b0e12")

    def _load_saved_config(self):
        if os.path.isfile(CONFIG_PATH):
            try:
                with open(CONFIG_PATH, "r", encoding="utf-8") as f:
                    data = json.load(f)
                self.scrcpy_dir.set(data.get("scrcpy_dir", ""))
                self.xess_dir.set(data.get("xess_dir", ""))
                self.xess_preset.set(data.get("xess_preset", "quality"))
                self.frame_gen.set(bool(data.get("frame_gen", True)))
                self.fg_mult.set(int(data.get("fg_mult", 4)))
                self.fg_profile.set(data.get("fg_profile", "codm"))
                self.codm_mode.set(data.get("codm_mode", "mp"))
                self.control_mode.set(data.get("control_mode", "auto"))
                self.pipeline_mode.set(bool(data.get("pipeline_mode", True)))
                self.max_size.set(int(data.get("max_size", 1920)))
                self.max_fps.set(int(data.get("max_fps", 60)))
                self.bitrate.set(int(data.get("bitrate", 16)))
                self.codec.set(data.get("codec", "h264"))
                self.orientation.set(data.get("orientation", "landscape"))
                km = data.get("keymap_path", DEFAULT_KEYMAP_PATH)
                if os.path.isfile(km):
                    self.keymap_path = km
            except Exception:
                pass

    def _save_config(self):
        data = {
            "scrcpy_dir": self.scrcpy_dir.get().strip(),
            "xess_dir": self.xess_dir.get().strip(),
            "xess_preset": self.xess_preset.get(),
            "frame_gen": self.frame_gen.get(),
            "fg_mult": self.fg_mult.get(),
            "fg_profile": self.fg_profile.get(),
            "codm_mode": self.codm_mode.get(),
            "control_mode": self.control_mode.get(),
            "pipeline_mode": self.pipeline_mode.get(),
            "max_size": self.max_size.get(),
            "max_fps": self.max_fps.get(),
            "bitrate": self.bitrate.get(),
            "codec": self.codec.get(),
            "orientation": self.orientation.get(),
            "keymap_path": self.keymap_path,
        }
        try:
            with open(CONFIG_PATH, "w", encoding="utf-8") as f:
                json.dump(data, f, indent=2)
        except Exception:
            pass

    def _build_ui(self):
        # Top folder selection bar
        top_card = tk.Frame(self.root, bg=PANEL, highlightbackground=BORDER, highlightthickness=1)
        top_card.pack(fill="x", padx=12, pady=(12, 6))

        tk.Label(
            top_card, text="1. Rutas de herramientas descomprimidas",
            bg=PANEL, fg=FG, font=("Sans", 11, "bold")
        ).grid(row=0, column=0, columnspan=4, sticky="w", padx=10, pady=(8, 4))

        # scrcpy folder row
        tk.Label(top_card, text="Carpeta scrcpy:", bg=PANEL, fg=FG).grid(row=1, column=0, sticky="w", padx=10, pady=4)
        sc_entry = tk.Entry(top_card, textvariable=self.scrcpy_dir, bg=PANEL_ALT, fg=FG, insertbackground=FG, relief="flat")
        sc_entry.grid(row=1, column=1, sticky="ew", padx=6, pady=4)
        ttk.Button(top_card, text="Seleccionar carpeta...", command=self._pick_scrcpy_dir).grid(row=1, column=2, padx=4, pady=4)
        self.lbl_scrcpy_status = tk.Label(top_card, text="Sin validar", bg=PANEL, fg=MUTED, font=("Sans", 9))
        self.lbl_scrcpy_status.grid(row=1, column=3, sticky="w", padx=10)

        # Intel XeSS SDK folder row
        tk.Label(top_card, text="Carpeta Intel XeSS SDK:", bg=PANEL, fg=FG).grid(row=2, column=0, sticky="w", padx=10, pady=(4, 8))
        xe_entry = tk.Entry(top_card, textvariable=self.xess_dir, bg=PANEL_ALT, fg=FG, insertbackground=FG, relief="flat")
        xe_entry.grid(row=2, column=1, sticky="ew", padx=6, pady=(4, 8))
        ttk.Button(top_card, text="Seleccionar carpeta...", command=self._pick_xess_dir).grid(row=2, column=2, padx=4, pady=(4, 8))
        self.lbl_xess_status = tk.Label(top_card, text="Sin seleccionar", bg=PANEL, fg=MUTED, font=("Sans", 9))
        self.lbl_xess_status.grid(row=2, column=3, sticky="w", padx=10, pady=(0, 6))

        top_card.columnconfigure(1, weight=1)

        # Device detection & Start bar
        dev_card = tk.Frame(self.root, bg=PANEL, highlightbackground=BORDER, highlightthickness=1)
        dev_card.pack(fill="x", padx=12, pady=6)

        tk.Label(dev_card, text="2. Dispositivo Android (Depuracion USB)", bg=PANEL, fg=FG, font=("Sans", 11, "bold")).pack(side="left", padx=10, pady=10)
        self.cmb_devices = ttk.Combobox(dev_card, textvariable=self.selected_device_label, state="readonly", width=44)
        self.cmb_devices.pack(side="left", padx=8, pady=10)
        self.cmb_devices.bind("<<ComboboxSelected>>", lambda _e: self._update_start_button_state())

        ttk.Button(dev_card, text="Actualizar USB", command=self._refresh_devices).pack(side="left", padx=4)
        self.lbl_dev_badge = tk.Label(dev_card, text="Buscando...", bg=PANEL, fg=WARN, font=("Sans", 9, "bold"))
        self.lbl_dev_badge.pack(side="left", padx=10)

        self.btn_start = ttk.Button(dev_card, text="INICIAR", style="Accent.TButton", command=self._toggle_session, state="disabled")
        self.btn_start.pack(side="right", padx=12, pady=8)

        # Main workspace split: Left (XeSS & Video) | Right (Keymapper Canvas)
        main_pane = tk.Frame(self.root, bg=BG)
        main_pane.pack(fill="both", expand=True, padx=12, pady=6)

        left_col = tk.Frame(main_pane, bg=PANEL, width=360, highlightbackground=BORDER, highlightthickness=1)
        left_col.pack(side="left", fill="y", padx=(0, 8))
        left_col.pack_propagate(False)

        self._build_settings_panel(left_col)

        right_col = tk.Frame(main_pane, bg=PANEL, highlightbackground=BORDER, highlightthickness=1)
        right_col.pack(side="left", fill="both", expand=True)

        self._build_keymapper_panel(right_col)

        # Bottom logs
        log_card = tk.Frame(self.root, bg=PANEL, height=120, highlightbackground=BORDER, highlightthickness=1)
        log_card.pack(fill="x", padx=12, pady=(4, 12))
        log_card.pack_propagate(False)

        self.txt_log = tk.Text(log_card, bg="#0c0f14", fg="#9cdcfe", font=("Monospace", 9), relief="flat", height=6)
        self.txt_log.pack(fill="both", expand=True, padx=6, pady=6)
        self.txt_log.configure(state="disabled")

    def _build_settings_panel(self, parent: tk.Frame):
        tk.Label(parent, text="3. XeSS, Control ADB y Video", bg=PANEL, fg=FG, font=("Sans", 11, "bold")).pack(anchor="w", padx=12, pady=(8, 4))

        frm = tk.Frame(parent, bg=PANEL)
        frm.pack(fill="x", padx=12)

        tk.Label(frm, text="Preset Reescalado XeSS:", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(anchor="w", pady=(1, 1))
        presets = [
            ("Off (Nativo 1.0x)", "off"),
            ("Ultra Quality (1.3x)", "ultra_quality"),
            ("Quality (1.5x)", "quality"),
            ("Balanced (1.7x)", "balanced"),
            ("Performance (2.0x)", "performance"),
            ("Ultra Performance (3.0x)", "ultra_performance"),
        ]
        self.preset_map = {label: val for label, val in presets}
        self.preset_rev = {val: label for label, val in presets}
        self.cmb_preset = ttk.Combobox(frm, values=[p[0] for p in presets], state="readonly")
        self.cmb_preset.set(self.preset_rev.get(self.xess_preset.get(), "Quality (1.5x)"))
        self.cmb_preset.bind("<<ComboboxSelected>>", self._on_preset_changed)
        self.cmb_preset.pack(fill="x", pady=(0, 4))

        tk.Label(frm, text="Frame Generation (XeSS-FG DG2):", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(anchor="w", pady=(1, 1))
        fg_opts = [
            ("Desactivado (1x real)", 1),
            ("2x (1 cuadro interp.)", 2),
            ("4x (3 cuadros interp.)", 4),
        ]
        self.fg_map = {label: val for label, val in fg_opts}
        self.fg_rev = {val: label for label, val in fg_opts}
        cur_fg = self.fg_mult.get() if self.frame_gen.get() else 1
        self.cmb_fg = ttk.Combobox(frm, values=[o[0] for o in fg_opts], state="readonly")
        self.cmb_fg.set(self.fg_rev.get(cur_fg, "4x (3 cuadros interp.)"))
        self.cmb_fg.bind("<<ComboboxSelected>>", self._on_fg_changed)
        self.cmb_fg.pack(fill="x", pady=(0, 4))

        # 2-column row: Perfil Juego + Modo CoDM (MP/BR)
        prof_row = tk.Frame(frm, bg=PANEL)
        prof_row.pack(fill="x", pady=(1, 4))
        prof_left = tk.Frame(prof_row, bg=PANEL)
        prof_left.pack(side="left", fill="x", expand=True, padx=(0, 4))
        tk.Label(prof_left, text="Perfil FG:", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(anchor="w")
        prof_opts = [
            ("CoDM (Anti-HUD)", "codm"),
            ("Ultra Nitido", "sharp"),
            ("Estandar", "standard"),
        ]
        self.prof_map = {label: val for label, val in prof_opts}
        self.prof_rev = {val: label for label, val in prof_opts}
        self.cmb_prof = ttk.Combobox(prof_left, values=[o[0] for o in prof_opts], state="readonly", width=15)
        self.cmb_prof.set(self.prof_rev.get(self.fg_profile.get(), "CoDM (Anti-HUD)"))
        self.cmb_prof.bind("<<ComboboxSelected>>", self._on_fg_profile_changed)
        self.cmb_prof.pack(fill="x")

        prof_right = tk.Frame(prof_row, bg=PANEL)
        prof_right.pack(side="left", fill="x", expand=True, padx=(4, 0))
        tk.Label(prof_right, text="HUD CoDM:", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(anchor="w")
        cm_opts = [
            ("Multijugador (MP)", "mp"),
            ("Battle Royale (BR)", "br"),
        ]
        self.cm_map = {label: val for label, val in cm_opts}
        self.cm_rev = {val: label for label, val in cm_opts}
        self.cmb_cm = ttk.Combobox(prof_right, values=[o[0] for o in cm_opts], state="readonly", width=15)
        self.cmb_cm.set(self.cm_rev.get(self.codm_mode.get(), "Multijugador (MP)"))
        self.cmb_cm.bind("<<ComboboxSelected>>", self._on_codm_mode_changed)
        self.cmb_cm.pack(fill="x")

        tk.Label(frm, text="Backend de Control (Emulador):", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(anchor="w", pady=(1, 1))
        ctrl_opts = [
            ("Auto (scrcpy + respaldo ADB)", "auto"),
            ("Solo scrcpy (baja latencia)", "scrcpy"),
            ("Solo ADB persistente (shell)", "adb"),
        ]
        self.ctrl_map = {label: val for label, val in ctrl_opts}
        self.ctrl_rev = {val: label for label, val in ctrl_opts}
        self.cmb_ctrl = ttk.Combobox(frm, values=[o[0] for o in ctrl_opts], state="readonly")
        self.cmb_ctrl.set(self.ctrl_rev.get(self.control_mode.get(), "Auto (scrcpy + respaldo ADB)"))
        self.cmb_ctrl.bind("<<ComboboxSelected>>", self._on_control_mode_changed)
        self.cmb_ctrl.pack(fill="x", pady=(0, 3))

        ttk.Checkbutton(frm, text="Sockets nativos + Keymapper en vivo", variable=self.pipeline_mode).pack(anchor="w", pady=1)

        ttk.Separator(parent, orient="horizontal").pack(fill="x", padx=12, pady=6)

        vid = tk.Frame(parent, bg=PANEL)
        vid.pack(fill="x", padx=12)

        row_v1 = tk.Frame(vid, bg=PANEL)
        row_v1.pack(fill="x", pady=2)
        tk.Label(row_v1, text="Size:", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(side="left")
        ttk.Combobox(row_v1, textvariable=self.max_size, values=[1280, 1600, 1920, 2560], width=6, state="readonly").pack(side="left", padx=(4, 12))
        tk.Label(row_v1, text="FPS:", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(side="left")
        ttk.Combobox(row_v1, textvariable=self.max_fps, values=[30, 60, 90, 120, 144], width=5, state="readonly").pack(side="right")

        row_v2 = tk.Frame(vid, bg=PANEL)
        row_v2.pack(fill="x", pady=2)
        tk.Label(row_v2, text="Mbps:", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(side="left")
        ttk.Combobox(row_v2, textvariable=self.bitrate, values=[4, 8, 16, 24, 32, 48], width=6, state="readonly").pack(side="left", padx=(4, 12))
        tk.Label(row_v2, text="Codec:", bg=PANEL, fg=MUTED, font=("Sans", 9)).pack(side="left")
        ttk.Combobox(row_v2, textvariable=self.codec, values=["h264", "h265", "av1"], width=5, state="readonly").pack(side="right")

        tk.Label(vid, text="Arc A770 OC + 8400F: h265 + Size 1280/1600 + Quality (1.5x) + 60 FPS + FG 4x + 16-24 Mbps.", bg=PANEL, fg=MUTED, font=("Sans", 8)).pack(anchor="w", pady=(1, 0))
        ttk.Checkbutton(vid, text="Sin audio (--no-audio)", variable=self.no_audio).pack(anchor="w", pady=(3, 0))
        ttk.Checkbutton(vid, text="Apagar pantalla fisica del celular", variable=self.turn_screen_off).pack(anchor="w", pady=0)
        ttk.Checkbutton(vid, text="Mantener pantalla despierta", variable=self.stay_awake).pack(anchor="w", pady=0)

        ttk.Separator(parent, orient="horizontal").pack(fill="x", padx=12, pady=6)

        # Modo Diablo ADB Boost strip
        diablo_box = tk.Frame(parent, bg=PANEL)
        diablo_box.pack(fill="x", padx=12, pady=(0, 4))
        self.btn_diablo = ttk.Button(
            diablo_box,
            text="ACTIVAR DIABLO (LIVE)",
            style="Danger.TButton",
            command=self._toggle_diablo_watch,
        )
        self.btn_diablo.pack(side="left", fill="x", expand=True, padx=(0, 4))
        self.btn_restore = ttk.Button(
            diablo_box,
            text="Restaurar",
            command=lambda: self._run_diablo_action("restore"),
        )
        self.btn_restore.pack(side="left", padx=(0, 4))
        self.btn_test_touch = ttk.Button(
            diablo_box,
            text="Probar Toque",
            command=self._run_touch_test,
        )
        self.btn_test_touch.pack(side="left")
        self.lbl_diablo = tk.Label(
            parent,
            text="Vigilancia en vivo: cierra apps, telemetria MIUI/Android y escaneos (protege CoDM y app activa).",
            bg=PANEL, fg=MUTED, font=("Sans", 8), justify="left", wraplength=330
        )
        self.lbl_diablo.pack(anchor="w", padx=12, pady=(0, 4))

        self.btn_game_mode = ttk.Button(
            parent,
            text="Capturar Teclado/Raton (Control en vivo)",
            command=self._toggle_game_capture,
        )
        self.btn_game_mode.pack(fill="x", padx=12, pady=3)
        tk.Label(
            parent,
            text="En ventana celular: F2 abre barra (+TECLA/+DISPARO/+APUNTAR/+MIRA/+WASD).\nClick vacio + tecla mapea al instante | Doble click reasigna.",
            bg=PANEL, fg=MUTED, font=("Sans", 8), justify="left"
        ).pack(anchor="w", padx=12)

    def _build_keymapper_panel(self, parent: tk.Frame):
        hdr = tk.Frame(parent, bg=PANEL)
        hdr.pack(fill="x", padx=12, pady=(10, 4))

        tk.Label(hdr, text="4. Mapeo Emulador (Teclas + Raton)", bg=PANEL, fg=FG, font=("Sans", 11, "bold")).pack(side="left")

        ttk.Button(hdr, text="Cargar Perfil", command=self._load_profile_dialog).pack(side="right", padx=2)
        ttk.Button(hdr, text="Guardar Perfil", command=self._save_profile_dialog).pack(side="right", padx=2)
        ttk.Button(hdr, text="Vertical / Horiz.", command=self._toggle_orientation).pack(side="right", padx=2)
        ttk.Button(hdr, text="Preset CoDM", style="Accent.TButton", command=self._load_codm_preset).pack(side="right", padx=4)

        tools = tk.Frame(parent, bg=PANEL_ALT)
        tools.pack(fill="x", padx=12, pady=4)

        ttk.Radiobutton(tools, text="Mover / Editar", variable=self.active_tool, value="select").pack(side="left", padx=6, pady=5)
        ttk.Radiobutton(tools, text="+ Tecla / Raton", variable=self.active_tool, value="tap").pack(side="left", padx=6, pady=5)
        ttk.Radiobutton(tools, text="+ WASD", variable=self.active_tool, value="dpad").pack(side="left", padx=6, pady=5)
        ttk.Radiobutton(tools, text="+ Aim", variable=self.active_tool, value="aim").pack(side="left", padx=6, pady=5)
        ttk.Button(tools, text="Eliminar", command=self._delete_selected_binding).pack(side="right", padx=6, pady=4)
        ttk.Button(tools, text="Overlay (F1)", command=lambda: self._send_core_cmd("TOGGLE_OVERLAY")).pack(side="right", padx=2, pady=4)
        ttk.Button(tools, text="Mapear encima (F2)", style="Accent.TButton", command=lambda: self._send_core_cmd("TOGGLE_EDIT")).pack(side="right", padx=4, pady=4)

        canvas_wrap = tk.Frame(parent, bg="#0b0e13")
        canvas_wrap.pack(fill="both", expand=True, padx=12, pady=(4, 10))

        self.canvas = tk.Canvas(canvas_wrap, bg="#0b0e13", highlightthickness=0)
        self.canvas.pack(fill="both", expand=True)
        self.canvas.bind("<Configure>", lambda _e: self._redraw_canvas())
        self.canvas.bind("<Button-1>", self._on_canvas_click)
        self.canvas.bind("<B1-Motion>", self._on_canvas_drag)
        self.canvas.bind("<ButtonRelease-1>", self._on_canvas_release)
        self.canvas.bind("<Double-Button-1>", self._on_canvas_double_click)
        self.canvas.bind("<Button-2>", lambda _e: self._on_mouse_btn("MMB", True))
        self.canvas.bind("<ButtonRelease-2>", lambda _e: self._on_mouse_btn("MMB", False))
        self.canvas.bind("<Button-3>", lambda _e: self._on_mouse_btn("RMB", True))
        self.canvas.bind("<ButtonRelease-3>", lambda _e: self._on_mouse_btn("RMB", False))

        # Live keyboard & mouse capture bindings
        self.root.bind("<KeyPress>", self._on_key_press)
        self.root.bind("<KeyRelease>", self._on_key_release)
        self.canvas.bind("<Motion>", self._on_canvas_motion)

    def _on_preset_changed(self, _e=None):
        label = self.cmb_preset.get()
        if label in self.preset_map:
            self.xess_preset.set(self.preset_map[label])

    def _on_fg_changed(self, _e=None):
        label = self.cmb_fg.get()
        if label in self.fg_map:
            val = self.fg_map[label]
            self.fg_mult.set(val)
            self.frame_gen.set(val > 1)

    def _on_fg_profile_changed(self, _e=None):
        label = self.cmb_prof.get()
        if label in self.prof_map:
            self.fg_profile.set(self.prof_map[label])

    def _on_codm_mode_changed(self, _e=None):
        label = self.cmb_cm.get()
        if label in self.cm_map:
            self.codm_mode.set(self.cm_map[label])

    def _on_control_mode_changed(self, _e=None):
        label = self.cmb_ctrl.get()
        if label in self.ctrl_map:
            self.control_mode.set(self.ctrl_map[label])

    def _ensure_c_core_ready(self):
        if not os.path.isfile(CORE_BIN):
            self._log("Compilando nucleo C (make)...")
            try:
                res = subprocess.run(["make"], cwd=BASE_DIR, capture_output=True, text=True)
                if res.returncode == 0:
                    self._log("Nucleo C compilado correctamente.")
                else:
                    self._log(f"Error al compilar C: {res.stderr}")
            except Exception as exc:
                self._log(f"No se pudo ejecutar make: {exc}")

    def _pick_scrcpy_dir(self):
        d = filedialog.askdirectory(title="Selecciona la carpeta de scrcpy descomprimida")
        if d:
            self.scrcpy_dir.set(d)
            self._save_config()
            self._probe_folders()
            self._refresh_devices()

    def _pick_xess_dir(self):
        d = filedialog.askdirectory(title="Selecciona la carpeta de Intel XeSS SDK descomprimida")
        if d:
            self.xess_dir.set(d)
            self._save_config()
            self._probe_folders()

    def _probe_folders(self):
        if not os.path.isfile(CORE_BIN):
            return
        cmd = [
            CORE_BIN, "--probe-paths",
            "--scrcpy-dir", self.scrcpy_dir.get().strip(),
            "--xess-dir", self.xess_dir.get().strip(),
        ]
        try:
            res = subprocess.run(cmd, capture_output=True, text=True, timeout=5)
            data = json.loads(res.stdout)
            self.probe_result = data

            if data.get("scrcpy_dir_valid"):
                ver = data.get("scrcpy_version") or "detectado"
                self.lbl_scrcpy_status.configure(text=f"OK (scrcpy {ver})", fg=SUCCESS)
            else:
                self.lbl_scrcpy_status.configure(text="Falta scrcpy/adb valido", fg=DANGER)

            msg = data.get("xess_status_msg", "")
            if data.get("has_xess_linux_so") or data.get("dg2_detected"):
                self.lbl_xess_status.configure(text=msg, fg=SUCCESS)
            elif data.get("has_xess_windows_dll") or data.get("xess_dir_valid"):
                self.lbl_xess_status.configure(text=msg, fg=WARN)
            else:
                self.lbl_xess_status.configure(text=msg, fg=SUCCESS if data.get("vulkan_device") else MUTED)

            self._update_start_button_state()
        except Exception as exc:
            self._log(f"Error verificando carpetas: {exc}")

    def _refresh_devices(self):
        if not os.path.isfile(CORE_BIN):
            self.root.after(2500, self._refresh_devices)
            return

        cmd = [
            CORE_BIN, "--list-devices",
            "--scrcpy-dir", self.scrcpy_dir.get().strip(),
        ]
        try:
            res = subprocess.run(cmd, capture_output=True, text=True, timeout=5)
            data = json.loads(res.stdout) if res.stdout.strip() else {"adb_found": False, "devices": []}
            self.devices = data.get("devices", [])

            labels = []
            for d in self.devices:
                conn = "USB" if d.get("is_usb") else "Red"
                model = d.get("model") or d.get("device") or "Android"
                state = d.get("state")
                tag = "LISTO" if d.get("ready") else state.upper()
                labels.append(f"[{conn}] {model} ({d.get('serial')}) - {tag}")

            self.cmb_devices["values"] = labels
            if labels:
                if self.selected_device_label.get() not in labels:
                    self.selected_device_label.set(labels[0])
                ready_count = sum(1 for d in self.devices if d.get("ready"))
                if ready_count > 0:
                    self.lbl_dev_badge.configure(text=f"{ready_count} dispositivo(s) USB listo(s)", fg=SUCCESS)
                else:
                    self.lbl_dev_badge.configure(text="Autoriza depuracion USB en tu celular", fg=WARN)
            else:
                self.selected_device_label.set("")
                if not data.get("adb_found"):
                    self.lbl_dev_badge.configure(text="ADB no encontrado", fg=DANGER)
                else:
                    self.lbl_dev_badge.configure(text="Ningun celular conectado por USB", fg=MUTED)

            self._update_start_button_state()
        except Exception:
            pass

        self.root.after(2500, self._refresh_devices)

    def _get_selected_device(self):
        idx = self.cmb_devices.current()
        if idx >= 0 and idx < len(self.devices):
            return self.devices[idx]
        return None

    def _update_start_button_state(self):
        if self.session_proc is not None:
            self.btn_start.configure(text="DETENER", style="Danger.TButton", state="normal")
            return
        dev = self._get_selected_device()
        valid_scrcpy = bool(self.probe_result.get("scrcpy_dir_valid"))
        ready_dev = bool(dev and dev.get("ready"))
        if valid_scrcpy and ready_dev:
            self.btn_start.configure(text="INICIAR", style="Accent.TButton", state="normal")
        else:
            self.btn_start.configure(text="INICIAR", style="Accent.TButton", state="disabled")

    def _toggle_session(self):
        if self.session_proc is not None:
            self._stop_session()
        else:
            self._start_session()

    def _start_session(self):
        dev = self._get_selected_device()
        if not dev or not dev.get("ready"):
            messagebox.showwarning("Dispositivo no listo", "Conecta un celular con depuracion USB autorizada.")
            return

        self._save_config()
        self._save_keymap_file(self.keymap_path)

        cmd = [
            CORE_BIN, "--run",
            "--scrcpy-dir", self.scrcpy_dir.get().strip(),
            "--xess-dir", self.xess_dir.get().strip(),
            "--serial", dev["serial"],
            "--keymap", self.keymap_path,
            "--xess-preset", self.xess_preset.get(),
            "--max-size", str(self.max_size.get()),
            "--max-fps", str(self.max_fps.get()),
            "--bitrate", str(self.bitrate.get()),
            "--codec", self.codec.get(),
        ]
        if self.frame_gen.get() and self.fg_mult.get() > 1:
            cmd.extend(["--frame-gen", "--fg-mult", str(self.fg_mult.get())])
        else:
            cmd.extend(["--fg-mult", "1"])
        cmd.extend([
            "--fg-profile", self.fg_profile.get(),
            "--codm-mode", self.codm_mode.get(),
            "--control-mode", self.control_mode.get(),
        ])
        if self.pipeline_mode.get():
            cmd.append("--pipeline-mode")
        if self.no_audio.get():
            cmd.append("--no-audio")
        if self.turn_screen_off.get():
            cmd.append("--turn-screen-off")
        if self.stay_awake.get():
            cmd.append("--stay-awake")

        self._log("Iniciando sesion: " + " ".join(cmd))
        self.session_proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
        threading.Thread(target=self._read_session_output, daemon=True).start()
        self._update_start_button_state()

    def _stop_session(self):
        if self.session_proc is None:
            return
        try:
            if self.session_proc.stdin:
                self.session_proc.stdin.write("QUIT\n")
                self.session_proc.stdin.flush()
            self.session_proc.wait(timeout=2)
        except Exception:
            try:
                self.session_proc.terminate()
            except Exception:
                pass
        self.session_proc = None
        self.game_capture_active = False
        self.btn_game_mode.configure(text="Capturar Teclado/Raton (Control en vivo)")
        self._update_start_button_state()

    def _read_session_output(self):
        proc = self.session_proc
        if not proc or not proc.stdout:
            return
        for line in proc.stdout:
            clean = line.rstrip("\r\n")
            self.log_queue.put(clean)
            if clean.startswith("[Keymap] SAVED "):
                saved_path = clean[len("[Keymap] SAVED "):].strip()
                if saved_path and os.path.isfile(saved_path):
                    def _sync_ui(p=saved_path):
                        self.keymap_path = p
                        self._load_keymap_file(p)
                        self._redraw_canvas()
                    self.root.after(0, _sync_ui)
        self.log_queue.put("[SESSION] Proceso finalizado.")
        self.session_proc = None
        self.root.after(0, self._update_start_button_state)

    def _send_core_cmd(self, cmd_line: str):
        if self.session_proc and self.session_proc.stdin:
            try:
                self.session_proc.stdin.write(cmd_line + "\n")
                self.session_proc.stdin.flush()
            except Exception:
                pass

    def _toggle_game_capture(self):
        self.game_capture_active = not self.game_capture_active
        self.last_mouse_x = None
        self.last_mouse_y = None
        if self.game_capture_active:
            self.btn_game_mode.configure(text="CAPTURANDO CONTROL (Pulsa ESC para salir)")
            self.canvas.focus_set()
            self._log("[Keymap] Captura de teclado/raton activada.")
        else:
            self.btn_game_mode.configure(text="Capturar Teclado/Raton (Control en vivo)")
            self._log("[Keymap] Captura de teclado/raton desactivada.")

    def _normalize_key_name(self, keysym: str) -> str:
        k = keysym.upper()
        mapping = {
            "RETURN": "ENTER",
            "ESCAPE": "ESC",
            "CONTROL_L": "CTRL",
            "CONTROL_R": "CTRL",
            "SHIFT_L": "SHIFT",
            "SHIFT_R": "SHIFT",
            "ALT_L": "ALT",
            "ALT_R": "ALT",
        }
        return mapping.get(k, k)

    def _on_key_press(self, event):
        if not self.game_capture_active:
            return
        key = self._normalize_key_name(event.keysym)
        if key == "ESC":
            self._toggle_game_capture()
            return
        if key not in self.pressed_keys:
            self.pressed_keys.add(key)
            self._send_core_cmd(f"KEY_DOWN {key}")

    def _on_key_release(self, event):
        if not self.game_capture_active:
            return
        key = self._normalize_key_name(event.keysym)
        if key in self.pressed_keys:
            self.pressed_keys.discard(key)
            self._send_core_cmd(f"KEY_UP {key}")

    def _on_mouse_btn(self, btn_name: str, is_down: bool):
        if not self.game_capture_active:
            return
        cmd = "MOUSE_BUTTON_DOWN" if is_down else "MOUSE_BUTTON_UP"
        self._send_core_cmd(f"{cmd} {btn_name}")

    def _on_canvas_motion(self, event):
        if not self.game_capture_active:
            return
        if self.last_mouse_x is not None and self.last_mouse_y is not None:
            dx = event.x - self.last_mouse_x
            dy = event.y - self.last_mouse_y
            if dx != 0 or dy != 0:
                self._send_core_cmd(f"MOUSE_DELTA {dx:.1f} {dy:.1f}")
        self.last_mouse_x = event.x
        self.last_mouse_y = event.y

    def _toggle_diablo_watch(self):
        if self.diablo_watch_proc is not None and self.diablo_watch_proc.poll() is None:
            self._stop_diablo_watch()
            return
        dev = self._get_selected_device()
        if not dev or not dev.get("ready"):
            messagebox.showwarning("Dispositivo no listo", "Conecta un celular con depuracion USB autorizada.")
            return
        if not os.path.isfile(CORE_BIN):
            self._log("[Modo Diablo] Nucleo C no compilado.")
            return

        cmd = [
            CORE_BIN, "--diablo-watch",
            "--scrcpy-dir", self.scrcpy_dir.get().strip(),
            "--serial", dev["serial"],
            "--watch-interval", "4",
        ]
        self._log(f"[MODO DIABLO LIVE] Iniciando vigilancia en tiempo real en {dev['serial']}...")
        self.btn_diablo.configure(text="DETENER DIABLO (VIGILANDO)")
        self.lbl_diablo.configure(text="Ejecutando limpieza inicial y activando vigilante ADB...", fg=WARN)
        try:
            self.diablo_watch_proc = subprocess.Popen(
                cmd,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                bufsize=1,
            )
            threading.Thread(target=self._read_diablo_watch_output, args=(self.diablo_watch_proc,), daemon=True).start()
        except Exception as exc:
            self.diablo_watch_proc = None
            self.btn_diablo.configure(text="ACTIVAR DIABLO (LIVE)")
            self.lbl_diablo.configure(text=f"Error iniciando vigilante: {exc}", fg=DANGER)

    def _stop_diablo_watch(self, quiet: bool = False):
        proc = self.diablo_watch_proc
        self.diablo_watch_proc = None
        if proc is not None:
            try:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=2)
            except Exception:
                try:
                    proc.kill()
                except Exception:
                    pass
        if not quiet:
            self.btn_diablo.configure(text="ACTIVAR DIABLO (LIVE)")
            self.lbl_diablo.configure(text="Vigilante Modo Diablo detenido.", fg=MUTED)
            self._log("[MODO DIABLO LIVE] Vigilante detenido.")

    def _read_diablo_watch_output(self, proc):
        if proc.stdout is None:
            return
        for raw in proc.stdout:
            line = raw.strip()
            if not line:
                continue
            if line.startswith("{"):
                try:
                    data = json.loads(line)
                    action = data.get("action", "")
                    if action == "boost_init":
                        rb = data.get("ram_before_mb", -1)
                        ra = data.get("ram_after_mb", -1)
                        apps = data.get("apps_stopped", 0)
                        tel = data.get("telemetry_stopped", 0)
                        msg = (
                            f"LIVE: {apps} apps, {tel} telemetria ({ra - rb:+d} MB RAM)"
                            if (rb >= 0 and ra >= 0)
                            else f"LIVE: {apps} apps, {tel} telemetria"
                        )
                        self.log_queue.put(f"[DIABLO LIVE] {msg}")
                        self.root.after(0, lambda m=msg: self.lbl_diablo.configure(text=m, fg=SUCCESS))
                    elif action == "watch":
                        cyc = data.get("cycle", 0)
                        ram = data.get("ram_mb", -1)
                        ak = data.get("apps_killed", 0)
                        tkill = data.get("telemetry_killed", 0)
                        enf = data.get("settings_enforced", 0)
                        last = data.get("last_killed", "")
                        fg = data.get("fg", "")
                        tail = f" | ult: {last}" if last else ""
                        ram_s = f"{ram} MB" if ram >= 0 else "?"
                        txt = f"VIGILANDO #{cyc} | RAM {ram_s} | Apps {ak} | Tel {tkill} | Ajustes {enf}{tail}"
                        if last or enf > 0 or cyc == 1 or (cyc % 10) == 0:
                            self.log_queue.put(f"[DIABLO LIVE] {txt} (fg={fg or '-'})")
                        self.root.after(0, lambda t=txt: self.lbl_diablo.configure(text=t, fg=SUCCESS))
                    elif action == "watch_stop":
                        self.log_queue.put(
                            f"[DIABLO LIVE] Resumen: ciclos={data.get('cycles', 0)} "
                            f"apps={data.get('apps_killed', 0)} tel={data.get('telemetry_killed', 0)}"
                        )
                    continue
                except Exception:
                    pass
            self.log_queue.put(f"[DIABLO LIVE] {line}")

        if self.diablo_watch_proc is proc:
            self.diablo_watch_proc = None
            self.root.after(0, lambda: self.btn_diablo.configure(text="ACTIVAR DIABLO (LIVE)"))

    def _run_diablo_action(self, action: str):
        dev = self._get_selected_device()
        if not dev or not dev.get("ready"):
            messagebox.showwarning("Dispositivo no listo", "Conecta un celular con depuracion USB autorizada.")
            return
        if not os.path.isfile(CORE_BIN):
            self._log("[Modo Diablo] Nucleo C no compilado.")
            return

        if action == "restore":
            self._stop_diablo_watch(quiet=True)

        flag = "--diablo-boost" if action == "boost" else "--diablo-restore"
        label = "MODO DIABLO" if action == "boost" else "Restaurar Celular"
        self.btn_diablo.configure(state="disabled")
        self.btn_restore.configure(state="disabled")
        self.lbl_diablo.configure(text=f"Ejecutando {label} via ADB...", fg=WARN)
        self._log(f"[{label}] Ejecutando en {dev['serial']}...")

        def worker():
            try:
                cmd = [
                    CORE_BIN, flag,
                    "--scrcpy-dir", self.scrcpy_dir.get().strip(),
                    "--serial", dev["serial"],
                ]
                res = subprocess.run(cmd, capture_output=True, text=True, timeout=45)
                data = json.loads(res.stdout) if res.stdout.strip().startswith("{") else {}
                ok = bool(data.get("ok"))
                rb = data.get("ram_before_mb", -1)
                ra = data.get("ram_after_mb", -1)
                apps = data.get("apps_stopped", 0)
                telemetry = data.get("telemetry_stopped", 0)
                notes = data.get("notes", res.stderr.strip() or "Sin respuesta")
                if rb >= 0 and ra >= 0:
                    delta = ra - rb
                    summary = f"{notes} | RAM: {rb}->{ra} MB ({delta:+d} MB) | Apps: {apps} | Telemetria: {telemetry}"
                else:
                    summary = f"{notes} | Apps: {apps} | Telemetria: {telemetry}"
                self._log(f"[{label}] {summary}")
                def finish_ui():
                    self.btn_diablo.configure(state="normal")
                    self.btn_restore.configure(state="normal")
                    color = SUCCESS if ok else DANGER
                    short = (
                        f"OK: {apps} apps, {telemetry} telemetria ({ra - rb:+d} MB)" if (ok and action == "boost" and rb >= 0 and ra >= 0)
                        else (f"OK: {apps} apps, {telemetry} telemetria" if (ok and action == "boost")
                              else ("Celular y telemetria restaurados." if ok else "Error ejecutando ADB."))
                    )
                    self.lbl_diablo.configure(text=short, fg=color)
                self.root.after(0, finish_ui)
            except Exception as exc:
                self._log(f"[{label}] Error: {exc}")
                def err_ui():
                    self.btn_diablo.configure(state="normal")
                    self.btn_restore.configure(state="normal")
                    self.lbl_diablo.configure(text=f"Error: {exc}", fg=DANGER)
                self.root.after(0, err_ui)

        threading.Thread(target=worker, daemon=True).start()

    def _run_touch_test(self):
        dev = self._get_selected_device()
        if not dev or not dev.get("ready"):
            messagebox.showwarning("Dispositivo no listo", "Conecta un celular con depuracion USB autorizada.")
            return
        if not os.path.isfile(CORE_BIN):
            self._log("[Probar Toque] Nucleo C no compilado.")
            return

        self.btn_test_touch.configure(state="disabled")
        self.lbl_diablo.configure(text="Probando inyeccion tactil ADB...", fg=WARN)
        self._log(f"[Probar Toque] Enviando tap de prueba ADB a {dev['serial']}...")

        def worker():
            try:
                cmd = [
                    CORE_BIN, "--test-touch",
                    "--scrcpy-dir", self.scrcpy_dir.get().strip(),
                    "--serial", dev["serial"],
                ]
                res = subprocess.run(cmd, capture_output=True, text=True, timeout=15)
                data = json.loads(res.stdout) if res.stdout.strip().startswith("{") else {}
                ok = bool(data.get("ok"))
                msg = data.get("message", res.stderr.strip() or "Sin respuesta")
                self._log(f"[Probar Toque] {'OK' if ok else 'BLOQUEADO'}: {msg}")

                def finish_ui():
                    self.btn_test_touch.configure(state="normal")
                    self.lbl_diablo.configure(
                        text="Toque ADB OK: el celular acepta clicks." if ok else "BLOQUEADO: Activa Depuracion USB (Ajustes de seguridad).",
                        fg=SUCCESS if ok else DANGER,
                    )
                self.root.after(0, finish_ui)
            except Exception as exc:
                self._log(f"[Probar Toque] Error: {exc}")

                def err_ui():
                    self.btn_test_touch.configure(state="normal")
                    self.lbl_diablo.configure(text=f"Error prueba toque: {exc}", fg=DANGER)
                self.root.after(0, err_ui)

        threading.Thread(target=worker, daemon=True).start()

    def _load_codm_preset(self):
        if os.path.isfile(CODM_KEYMAP_PATH):
            self.keymap_path = CODM_KEYMAP_PATH
            self._load_keymap_file(CODM_KEYMAP_PATH)
            self.orientation.set("landscape")
            self.fg_profile.set("codm")
            self.cmb_prof.set(self.prof_rev.get("codm", "CoDM (Anti-HUD)"))
            self._redraw_canvas()
            self._save_config()
            if self.session_proc is not None:
                self._send_core_cmd(f"RELOAD_KEYMAP {CODM_KEYMAP_PATH}")
            self._log(f"[Keymap] Preset CoDM Emulador cargado ({len(self.bindings)} controles: WASD, TAB Aim, LMB, RMB...).")
        else:
            messagebox.showerror("Preset no encontrado", f"No existe {CODM_KEYMAP_PATH}")

    # --- Visual Keymapper Canvas ---
    def _phone_rect(self):
        cw = max(self.canvas.winfo_width(), 320)
        ch = max(self.canvas.winfo_height(), 280)
        pad = 24
        avail_w = cw - pad * 2
        avail_h = ch - pad * 2
        aspect = (16.0 / 9.0) if self.orientation.get() == "landscape" else (9.0 / 16.0)
        if avail_w / avail_h > aspect:
            ph = avail_h
            pw = ph * aspect
        else:
            pw = avail_w
            ph = pw / aspect
        x0 = (cw - pw) / 2.0
        y0 = (ch - ph) / 2.0
        return x0, y0, pw, ph

    def _redraw_canvas(self):
        self.canvas.delete("all")
        x0, y0, pw, ph = self._phone_rect()

        # Phone bezel & screen
        self.canvas.create_rectangle(x0 - 8, y0 - 8, x0 + pw + 8, y0 + ph + 8, outline="#3a4556", width=3, fill="#090c10")
        self.canvas.create_rectangle(x0, y0, x0 + pw, y0 + ph, outline=ACCENT, width=1, fill="#141b24")

        # Subtle reference grid
        for i in range(1, 4):
            gx = x0 + (pw * i / 4.0)
            gy = y0 + (ph * i / 4.0)
            self.canvas.create_line(gx, y0, gx, y0 + ph, fill="#1c2430", dash=(3, 4))
            self.canvas.create_line(x0, gy, x0 + pw, gy, fill="#1c2430", dash=(3, 4))

        for idx, b in enumerate(self.bindings):
            cx = x0 + b["nx"] * pw
            cy = y0 + b["ny"] * ph
            is_sel = (idx == self.selected_idx)
            btype = b.get("type", "tap")

            if btype == "dpad":
                r = b.get("radius", 0.1) * min(pw, ph)
                self.canvas.create_oval(
                    cx - r, cy - r, cx + r, cy + r,
                    outline="#ffd166" if is_sel else "#2ea043",
                    width=3 if is_sel else 2,
                    fill="#182a24",
                )
                txt = f"{b.get('key_up','W')}/{b.get('key_left','A')}/{b.get('key_down','S')}/{b.get('key_right','D')}"
                self.canvas.create_text(cx, cy, text=txt, fill=FG, font=("Sans", 9, "bold"))
            elif btype == "aim":
                r = 28
                self.canvas.create_oval(
                    cx - r, cy - r, cx + r, cy + r,
                    outline="#ffd166" if is_sel else "#ff7b72",
                    width=3 if is_sel else 2,
                    fill="#2b1820",
                )
                self.canvas.create_line(cx - 14, cy, cx + 14, cy, fill="#ff7b72")
                self.canvas.create_line(cx, cy - 14, cx, cy + 14, fill="#ff7b72")
                self.canvas.create_text(cx, cy + r + 11, text=f"AIM ({b.get('key','TAB')})", fill="#ffa198", font=("Sans", 8, "bold"))
            else:
                r = 20
                self.canvas.create_oval(
                    cx - r, cy - r, cx + r, cy + r,
                    outline="#ffd166" if is_sel else ACCENT,
                    width=3 if is_sel else 2,
                    fill="#13293d",
                )
                self.canvas.create_text(cx, cy, text=b.get("key", "?"), fill=FG, font=("Sans", 9, "bold"))
                if b.get("label"):
                    self.canvas.create_text(cx, cy + r + 10, text=b["label"], fill=MUTED, font=("Sans", 8))

    def _hit_test(self, mx, my):
        x0, y0, pw, ph = self._phone_rect()
        for idx in range(len(self.bindings) - 1, -1, -1):
            b = self.bindings[idx]
            cx = x0 + b["nx"] * pw
            cy = y0 + b["ny"] * ph
            r = (b.get("radius", 0.1) * min(pw, ph)) if b["type"] == "dpad" else 26
            if (mx - cx) ** 2 + (my - cy) ** 2 <= r ** 2:
                return idx
        return None

    def _on_canvas_click(self, event):
        if self.game_capture_active:
            self._on_mouse_btn("LMB", True)
            return
        x0, y0, pw, ph = self._phone_rect()
        if not (x0 <= event.x <= x0 + pw and y0 <= event.y <= y0 + ph):
            return

        nx = max(0.02, min(0.98, (event.x - x0) / pw))
        ny = max(0.02, min(0.98, (event.y - y0) / ph))
        tool = self.active_tool.get()

        if tool == "select":
            hit = self._hit_test(event.x, event.y)
            self.selected_idx = hit
            self.drag_idx = hit
            self._redraw_canvas()
            return

        if tool == "tap":
            key = simpledialog.askstring(
                "Asignar Tecla / Boton Raton",
                "Tecla o boton (ej. SPACE, E, R, LMB, RMB, MMB, MOUSE4, MOUSE5):",
                parent=self.root,
            )
            if not key:
                return
            label = simpledialog.askstring("Etiqueta", "Nombre de accion (ej. Disparar):", parent=self.root) or key.upper()
            self.bindings.append({"type": "tap", "label": label, "key": key.strip().upper(), "nx": round(nx, 3), "ny": round(ny, 3)})
        elif tool == "dpad":
            self.bindings.append({
                "type": "dpad", "label": "Movimiento", "nx": round(nx, 3), "ny": round(ny, 3),
                "radius": 0.11, "key_up": "W", "key_down": "S", "key_left": "A", "key_right": "D"
            })
        elif tool == "aim":
            key = simpledialog.askstring("Tecla Aim", "Tecla para activar/soltar camara (ej. TAB):", initialvalue="TAB", parent=self.root) or "TAB"
            self.bindings.append({
                "type": "aim", "label": "Camara", "key": key.strip().upper(),
                "nx": round(nx, 3), "ny": round(ny, 3), "sensitivity": 1.4
            })

        self.selected_idx = len(self.bindings) - 1
        self.active_tool.set("select")
        self._save_keymap_file(self.keymap_path)
        self._redraw_canvas()

    def _on_canvas_drag(self, event):
        if self.drag_idx is None:
            return
        x0, y0, pw, ph = self._phone_rect()
        nx = max(0.02, min(0.98, (event.x - x0) / pw))
        ny = max(0.02, min(0.98, (event.y - y0) / ph))
        self.bindings[self.drag_idx]["nx"] = round(nx, 3)
        self.bindings[self.drag_idx]["ny"] = round(ny, 3)
        self._redraw_canvas()

    def _on_canvas_release(self, _event):
        if self.game_capture_active:
            self._on_mouse_btn("LMB", False)
            return
        if self.drag_idx is not None:
            self._save_keymap_file(self.keymap_path)
            self.drag_idx = None

    def _on_canvas_double_click(self, event):
        hit = self._hit_test(event.x, event.y)
        if hit is None:
            return
        b = self.bindings[hit]
        if b["type"] in ("tap", "aim"):
            new_key = simpledialog.askstring("Cambiar Tecla", "Nueva tecla:", initialvalue=b.get("key", ""), parent=self.root)
            if new_key:
                b["key"] = new_key.strip().upper()
                self._save_keymap_file(self.keymap_path)
                self._redraw_canvas()

    def _delete_selected_binding(self):
        if self.selected_idx is not None and 0 <= self.selected_idx < len(self.bindings):
            self.bindings.pop(self.selected_idx)
            self.selected_idx = None
            self._save_keymap_file(self.keymap_path)
            self._redraw_canvas()

    def _toggle_orientation(self):
        self.orientation.set("portrait" if self.orientation.get() == "landscape" else "landscape")
        self._redraw_canvas()

    def _load_keymap_file(self, path: str):
        if os.path.isfile(path):
            try:
                with open(path, "r", encoding="utf-8") as f:
                    data = json.load(f)
                self.bindings = data.get("bindings", [])
                if data.get("orientation") in ("portrait", "landscape"):
                    self.orientation.set(data["orientation"])
            except Exception:
                self.bindings = []

    def _save_keymap_file(self, path: str):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        data = {
            "name": "Custom Keymap",
            "orientation": self.orientation.get(),
            "bindings": self.bindings,
        }
        with open(path, "w", encoding="utf-8") as f:
            json.dump(data, f, indent=2)
        if self.session_proc is not None:
            self._send_core_cmd(f"RELOAD_KEYMAP {path}")

    def _load_profile_dialog(self):
        p = filedialog.askopenfilename(title="Cargar perfil de teclas", filetypes=[("JSON", "*.json")])
        if p:
            self.keymap_path = p
            self._load_keymap_file(p)
            self._redraw_canvas()
            self._save_config()

    def _save_profile_dialog(self):
        p = filedialog.asksaveasfilename(title="Guardar perfil de teclas", defaultextension=".json", filetypes=[("JSON", "*.json")])
        if p:
            self.keymap_path = p
            self._save_keymap_file(p)
            self._save_config()

    def _log(self, msg: str):
        self.log_queue.put(msg)

    def _poll_queues(self):
        while not self.log_queue.empty():
            line = self.log_queue.get_nowait()
            self.txt_log.configure(state="normal")
            self.txt_log.insert("end", line + "\n")
            self.txt_log.see("end")
            self.txt_log.configure(state="disabled")
        self.root.after(100, self._poll_queues)


def main():
    root = tk.Tk()
    app = ScrcpyXessLauncher(root)
    root.protocol("WM_DELETE_WINDOW", lambda: (app._stop_diablo_watch(quiet=True), app._stop_session(), root.destroy()))
    root.mainloop()


if __name__ == "__main__":
    main()
