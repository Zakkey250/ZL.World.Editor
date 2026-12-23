"""Windows desktop interface for the local W2C to MW Converter."""

import os
from pathlib import Path
from queue import Empty, Queue
from threading import Event, Thread
from time import perf_counter
import tkinter as tk
from tkinter import filedialog, font, messagebox, ttk
import webbrowser

from PIL import Image, ImageOps, ImageTk

from build_world import CORE, STREAM, mw_inputs, mw_target_base
from convert import bundled_component, check_conversion_space, convert, resource_archives
from converter_locale import LANGUAGES, detail as localized_detail, locale_label, set_locale_label, tr
from install import (
    ASI, CONTROL, MANIFEST, SETTINGS, SUNSET_TRANSACTION, checked_package, install, install_sunset, installer_lock, recover,
    require_game_closed, unplaced_package_present,
)
from package_layout import RULES
from preflight import CATALOG, OPTIONAL_GAMEPLAY, check_target, checked_folder, runtime_rows, source_rows, sunset_row
from rc7_originals import find_united_originals
from rc7_atmosphere import runtime as atmosphere_module
from component_install import UNITED


SURFACE = "#0e0f08"
PANEL = "#1b1c14"
CARD = "#202018"
BORDER = "#47483b"
TEXT = "#f2f3e9"
MUTED = "#c8c7b7"
ACCENT = "#d1e895"
WARNING = "#f1c27a"
ERROR = "#ffb4a9"
STEPS = ("ようこそ", "原本の選択", "ワールド構成", "原本・環境確認", "変更内容の確認", "変換と配置")
QUALITY_DETAILS = ("標準の World テクスチャ", "高品質の World テクスチャ", "高品質の Carbon・MW テクスチャ")
FEATURE_LIMITATIONS = {
    "Dynamic physics and breakage for unmatched props": "MW原本と一致しない小物の移動・当たり判定・破壊",
    "Carbon pursuit breakers and their cameras": "Carbon固有のパースートブレーカーと専用カメラ",
}
RELEASE_NAME = "W2CtoMW"
RELEASE_VERSION = "β 0.1.0"
ASSETS = Path(__file__).resolve().with_name("assets")
ART = ASSETS / "rc7"
MAP_FILES = {"standard": "W2C map.png", "united": "World United map.png"}
SUNSET_PRESET = Path(__file__).resolve().parent / "presets/SunSet"
WINDOWS = Path(os.environ.get("WINDIR", r"C:\Windows"))


class ConversionCancelled(Exception):
    pass


class ConverterWindow:
    def __init__(self, root):
        self.root = root
        self.rc7 = (ART / "header.png").is_file()
        self.language = tk.StringVar(master=root, value=locale_label())
        self.root.title(f"{RELEASE_NAME} {RELEASE_VERSION}")
        self.root.geometry("1060x725")
        self.root.minsize(960, 665)
        self.root.configure(bg=SURFACE)
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.paths = {name: tk.StringVar() for name in ("w2c", "mw", "mw_reference", "output", "united")}
        self.rc7_edition = tk.StringVar(value="standard")
        self.views = tk.Frame(root, bg=SURFACE)
        self.views.pack(fill="both", expand=True)
        self.current_page = None
        self.page_motion = None
        self.page_step = 0
        self.drawer_motion = None
        self.map_art = {}
        self.header_art = None
        self.quality = tk.StringVar(value="X360")
        self.world_united = None
        self.atmosphere = tk.BooleanVar(value=False)
        self.install_atmosphere = None
        self.pack_atmosphere = None
        self.cancellation = Event()
        self.events = Queue()
        self.busy = False
        self.can_cancel = False
        self.result = None
        self.existing_package = None
        self.font = "Noto Sans JP" if "Noto Sans JP" in font.families() else "Yu Gothic UI"
        self.heading_font = "Geist" if "Geist" in font.families() else "Segoe UI"
        self.radios = {state: tk.PhotoImage(file=ASSETS / f"radio-{state}.png")
                       for state in ("selected", "unselected")}
        self.configure_styles()
        self.show_welcome()
        self.root.after(80, self.poll)

    def configure_styles(self):
        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure("TButton", font=(self.font, 10), padding=(15, 9), background=PANEL,
                        foreground=TEXT, bordercolor=BORDER, lightcolor=PANEL, darkcolor=PANEL)
        style.map("TButton", background=[("active", BORDER)], foreground=[("disabled", MUTED)])
        style.configure("Primary.TButton", background=ACCENT, foreground=SURFACE,
                        lightcolor=ACCENT, darkcolor=ACCENT)
        style.map("Primary.TButton", background=[("disabled", BORDER), ("active", "#e4f4b6")])
        style.configure("TCheckbutton", background=SURFACE, foreground=TEXT, font=(self.font, 10))
        style.map("TCheckbutton", background=[("active", SURFACE)], foreground=[("active", ACCENT)])
        style.configure("TEntry", padding=(12, 9), fieldbackground=SURFACE, foreground=TEXT,
                        insertcolor=TEXT, bordercolor=BORDER, lightcolor=BORDER, darkcolor=BORDER)
        style.configure("Horizontal.TProgressbar", troughcolor=BORDER, background=ACCENT,
                        bordercolor=SURFACE, lightcolor=ACCENT, darkcolor=ACCENT)

    def label(self, parent, text, *, fg=TEXT, bg=SURFACE, size=11, bold=False, family=None, **kwargs):
        return tk.Label(parent, text=text, fg=fg, bg=bg, anchor="w", justify="left",
                        font=(family or self.font, size, "bold" if bold else "normal"), **kwargs)

    def animate(self, slot, duration, redraw, finish):
        began = perf_counter()

        def tick():
            progress = min(1, (perf_counter() - began) / duration)
            redraw(1 - (1 - progress) ** 3)
            if progress == 1:
                setattr(self, slot, None)
                finish()
            else:
                setattr(self, slot, self.root.after(15, tick))

        setattr(self, slot, self.root.after_idle(tick))

    def show_page(self, step):
        previous = self.current_page
        direction = -1 if step < self.page_step else 1
        self.page_step = step
        for name in ("page_motion", "drawer_motion"):
            pending = getattr(self, name)
            if pending is not None:
                self.root.after_cancel(pending)
                setattr(self, name, None)
        for child in self.views.winfo_children():
            if child is not previous:
                child.destroy()
        page = self.current_page = tk.Frame(self.views, bg=SURFACE)
        if previous is None:
            page.place(relwidth=1, relheight=1)
            return page
        page.place(relx=direction, relwidth=1, relheight=1)
        page.lift()

        def draw(progress):
            previous.place_configure(relx=-direction * progress)
            page.place_configure(relx=direction * (1 - progress))

        self.animate("page_motion", 0.25, draw, previous.destroy)
        return page

    def header(self, top, step):
        if self.rc7 and self.header_art is None:
            with Image.open(ART / "header.png") as source:
                self.header_art = source.convert("RGB")
        if self.header_art is not None:
            background = tk.Label(top, bg="#050609", borderwidth=0)
            background.place(relwidth=1, relheight=1)

            def resize(event):
                if event.width < 2 or event.height < 2:
                    return
                image = ImageOps.fit(self.header_art, (event.width, event.height), centering=(0.5, 0.75),
                                     method=Image.Resampling.LANCZOS)
                background.photo = ImageTk.PhotoImage(image, master=top)
                background.configure(image=background.photo)

            top.bind("<Configure>", resize)
        title_background = "#050609" if self.rc7 else PANEL
        self.label(top, RELEASE_NAME, bg=title_background, size=18, bold=True,
                   family=self.heading_font).pack(side="left", padx=(24, 15))
        self.label(top, RELEASE_VERSION, bg=title_background, fg=ACCENT,
                   size=9).pack(side="left")
        if step <= 2:
            languages = ttk.Combobox(top, textvariable=self.language, values=LANGUAGES, state="readonly", width=11)
            languages.pack(side="right", padx=24)
            languages.bind("<<ComboboxSelected>>", self.change_language)

    def page(self, step, title, description, *, scroll=False):
        self.root.unbind("<MouseWheel>")
        page = self.show_page(step)
        top = tk.Frame(page, bg=PANEL, height=108 if self.rc7 else 68)
        top.pack(fill="x")
        top.pack_propagate(False)
        self.header(top, step)
        tk.Frame(page, bg=BORDER, height=1).pack(fill="x")
        self.footer = tk.Frame(page, bg=PANEL, height=76)
        self.footer.pack(side="bottom", fill="x")
        self.footer.pack_propagate(False)
        tk.Frame(page, bg=BORDER, height=1).pack(side="bottom", fill="x")
        rail = tk.Frame(page, width=202 if self.rc7 else 224, bg=PANEL)
        rail.pack(side="left", fill="y")
        rail.pack_propagate(False)
        for number, name in enumerate(STEPS):
            mark = "✓" if number < step else "●" if number == step else "○"
            bg = CARD if number == step else PANEL
            row = tk.Frame(rail, bg=bg, height=46)
            row.pack(fill="x", padx=19, pady=(17 if number == 1 else 12, 0))
            row.pack_propagate(False)
            self.label(row, mark, bg=bg, fg=ACCENT if number <= step else MUTED, bold=True).pack(side="left", padx=10)
            self.label(row, tr(name), bg=bg, fg=TEXT if number <= step else MUTED, bold=True).pack(side="left")
        self.content = tk.Frame(page, bg=SURFACE)
        self.content.pack(fill="both", expand=True, padx=26, pady=18)
        self.label(self.content, title, size=24, bold=True).pack(fill="x")
        self.label(self.content, description, fg=MUTED, size=10, wraplength=680).pack(fill="x", pady=(10, 14))
        if scroll:
            area = tk.Frame(self.content, bg=SURFACE)
            area.pack(fill="both", expand=True)
            canvas = tk.Canvas(area, bg=SURFACE, highlightthickness=0, yscrollincrement=16)
            scrollbar = ttk.Scrollbar(area, orient="vertical", command=canvas.yview)
            scrollbar.pack(side="right", fill="y", padx=(8, 0))
            canvas.pack(side="left", fill="both", expand=True)
            canvas.configure(yscrollcommand=scrollbar.set)
            self.content = tk.Frame(canvas, bg=SURFACE)
            window = canvas.create_window(0, 0, anchor="nw", window=self.content)
            self.content.bind("<Configure>", lambda _: canvas.configure(scrollregion=canvas.bbox("all")))
            canvas.bind("<Configure>", lambda event: canvas.itemconfigure(window, width=event.width))
            self.root.bind("<MouseWheel>", lambda event: canvas.yview_scroll(-event.delta // 120, "units"))

    def button(self, title, command, *, primary=False, footer=False, state="normal"):
        button = ttk.Button(self.footer if footer else self.content, text=title, command=command,
                            style="Primary.TButton" if primary else "TButton", state=state)
        if footer:
            button.pack(side="right" if primary else "left", padx=20, pady=15)
        else:
            button.pack(anchor="w", pady=(0, 10))
        return button

    def field(self, title, key, *, parent=None):
        parent = parent or self.content
        self.label(parent, title, size=10).pack(fill="x")
        row = tk.Frame(parent, bg=SURFACE)
        row.pack(fill="x", pady=(4, 12))
        ttk.Entry(row, textvariable=self.paths[key]).pack(side="left", fill="x", expand=True)
        ttk.Button(row, text=tr('参照'), command=lambda: self.browse(key)).pack(side="left", padx=(12, 0))

    def browse(self, key):
        path = filedialog.askdirectory(parent=self.root, title=tr('フォルダーを選ぶ'))
        if path:
            if key == "output":
                path = Path(path) / f"W2CMW-{self.quality.get()}"
            self.paths[key].set(str(path))

    def card(self, title, detail, status="", color=ACCENT):
        frame = tk.Frame(self.content, bg=PANEL, highlightthickness=1, highlightbackground=BORDER,
                         padx=12, pady=8)
        frame.pack(fill="x", pady=(0, 10))
        if status:
            self.label(frame, status, bg=PANEL, fg=color, bold=True).pack(side="right", padx=(10, 0))
        self.label(frame, tr(title), bg=PANEL, bold=True).pack(fill="x")
        self.label(frame, localized_detail(detail), bg=PANEL, fg=MUTED, size=9, wraplength=560).pack(fill="x")

    def show_welcome(self):
        self.page(0, tr("ようこそ"),
                  tr("W2C 2.0.0のワールドを Need for Speed Most Wanted で使える形式に変換します。"), scroll=True)
        self.card(tr("用意するもの"), tr("展開した W2C 2.0.0 と、未改造の Most Wanted のフォルダーを用意してください。"))
        self.card(tr("同梱の追加資源"), tr("CarbonとUndercoverの変換済み資源を使用します。World Unitedは任意です。"))
        self.card(tr("取り扱いと配布ルール"),
                  tr("ご自身の原本を使い、ゲームとは別のフォルダーに出力してください。配置前にゲームを終了してください。\nW2C・World Unitedの原本と、それらから生成したワールドパックの再配布は禁止です。\n本MODは無償のファン作品です。Electronic Artsとの提携・公認はありません。"))
        self.card(tr("クレジット"), "W2C 2.0.0 · MaxHwoy\nWorld United · WorldUnited.gg\nCarbon / Undercover · Electronic Arts")
        self.button(tr("次へ"), self.show_inputs, primary=True, footer=True)

    def show_inputs(self):
        self.existing_package = None
        self.page(1, tr('変換元を選ぶ'), tr('W2C 2.0.0の展開フォルダーと、使用する原本品質を指定してください。'), scroll=True)
        self.field(tr('W2C 2.0.0 原本（必須）'), "w2c")
        self.field(tr('Most Wanted の導入先'), "mw")
        self.field(tr("純正MWの参考元（Reduxなどでワールドを改造済みの場合）"), "mw_reference")
        self.field(tr('変換出力先 ※インストールとは別に指定してください'), "output")
        self.label(self.content, tr('原本の品質'), bold=True).pack(fill="x", pady=(1, 8))
        quality_row = tk.Frame(self.content, bg=SURFACE)
        quality_row.pack(fill="x")
        choices = {}
        for column, (quality, detail) in enumerate(zip(CATALOG["qualities"], QUALITY_DETAILS)):
            quality_row.columnconfigure(column, weight=1, uniform="quality")
            option = tk.Frame(quality_row, bg=PANEL, highlightthickness=1, highlightbackground=BORDER, padx=10, pady=10)
            option.grid(row=0, column=column, sticky="ew", padx=(0 if column == 0 else 7, 0))
            radio = tk.Radiobutton(option, text=quality, variable=self.quality, value=quality, indicatoron=False,
                                   compound="left", font=(self.heading_font, 16, "bold"), bd=0, padx=0, pady=0,
                                   highlightbackground=BORDER, activeforeground=ACCENT, fg=TEXT)
            radio.pack(anchor="w")
            caption = self.label(option, tr(detail), fg=MUTED, bg=PANEL, size=9)
            caption.pack(anchor="w")
            choices[quality] = (option, radio, caption)

        def refresh_choices(*_):
            for quality, (option, radio, caption) in choices.items():
                selected = quality == self.quality.get()
                bg = CARD if selected else PANEL
                option.configure(bg=bg)
                caption.configure(bg=bg)
                radio.configure(image=self.radios["selected" if selected else "unselected"], bg=bg,
                                selectcolor=bg, activebackground=bg, fg=ACCENT if selected else TEXT)

        for _, radio, _ in choices.values():
            radio.configure(command=refresh_choices)
        for quality, (_, _, caption) in choices.items():
            caption.bind("<Button-1>", lambda _, value=quality: (self.quality.set(value), refresh_choices()))
        refresh_choices()
        self.button(tr('戻る'), self.show_welcome, footer=True)
        self.button(tr('変換済みパックを配置'), self.choose_existing_package, footer=True)
        self.button(tr('次へ'), self.validate_input_folders, primary=True, footer=True)

    def validate_input_folders(self):
        try:
            w2c = self.get_folder("w2c", tr("W2C 2.0.0原本"))
            mw = self.get_folder("mw", tr("Most Wanted の導入先"))
            reference = (self.get_folder("mw_reference", tr("純正MWの参考元"))
                         if self.paths["mw_reference"].get().strip() else mw)
            value = self.paths["output"].get().strip()
            if not value:
                raise ValueError(tr("新しい出力フォルダーを指定してください。"))
            output = Path(value).resolve()
            if output.exists() or not output.parent.is_dir() or any(output.is_relative_to(p) for p in (mw, w2c, reference)):
                raise ValueError(tr("W2CとMost Wantedのフォルダー外に新しい出力先を指定してください。"))
        except (OSError, ValueError) as error:
            messagebox.showerror(tr("入力を確認"), localized_detail(str(error)), parent=self.root)
            return
        self.output = output
        self.show_world_options()

    def load_map(self, edition):
        if edition not in self.map_art:
            with Image.open(ART / MAP_FILES[edition]) as image:
                self.map_art[edition] = image.convert("RGB")
        return self.map_art[edition]

    def show_world_options(self):
        self.page(2, tr("World Unitedの組み込み"),
                  tr("任意でUnited要素を取り込むことができます。") + "\n"
                  + tr("どちらを選んでも、トライシティベイとそのマップが追加されます。"))
        preview_panel = tk.Frame(self.content, bg="#061121", highlightbackground=BORDER, highlightthickness=1)
        preview_panel.pack(side="right", fill="both", expand=True, padx=(18, 0))
        self.map_drawer = tk.Canvas(preview_panel, bg="#061121", highlightthickness=0, width=380, height=340)
        self.map_drawer.pack(fill="both", expand=True)
        self.map_drawer.bind("<Configure>", lambda _: self.refresh_map())
        self.map_drawer.bind("<Button-1>", self.enlarge_map)
        self.map_drawer.bind("<Return>", self.enlarge_map)
        self.map_drawer.configure(takefocus=True, cursor="hand2")
        self.map_photos = {}
        self.drawer_size = ()
        self.displayed_edition = self.rc7_edition.get()
        self.label(preview_panel, tr("地図をクリックして拡大"), bg="#061121", fg=MUTED, size=9).pack(pady=5)

        options = tk.Frame(self.content, bg=SURFACE, width=270)
        options.pack(side="left", fill="y")
        items = (
            ("standard", "W2Cのみ",
             "サンフアン入口を除き、W2Cの未開通区間はそのままです。サンフアンはゲーム内マップには表示されません。"),
            ("united", "Unitedを組み込む",
             "W2Cで未開通だった区間が開通します。サンフアンはゲーム内マップにも表示されます。"),
        )
        for edition, title, description in items:
            tile = tk.Frame(options, bg=PANEL, highlightbackground=BORDER, highlightthickness=1, padx=12, pady=10)
            tile.pack(fill="x", pady=(0, 10))
            button = tk.Radiobutton(tile, text=tr(title), value=edition, variable=self.rc7_edition,
                                    command=self.change_world, anchor="w", font=(self.font, 11, "bold"),
                                    bg=PANEL, fg=TEXT, activebackground=PANEL, activeforeground=ACCENT,
                                    selectcolor=SURFACE, highlightbackground=PANEL, wraplength=220, justify="left")
            button.pack(fill="x")
            label = self.label(tile, tr(description), bg=PANEL, fg=MUTED, size=9, wraplength=220)
            label.pack(fill="x", padx=(23, 0))
            label.bind("<Button-1>", lambda _, radio=button: radio.invoke())
        # Reserve the same preview area in both modes so switching the map does
        # not resize and interrupt the drawer animation.
        slot = tk.Frame(options, bg=SURFACE, width=270, height=79)
        slot.pack(fill="x")
        slot.pack_propagate(False)
        self.united_input = tk.Frame(slot, bg=SURFACE)
        self.field(tr("UnitedクライアントまたはMOD保存先"), "united", parent=self.united_input)
        self.update_united_input()
        self.button(tr("戻る"), self.show_inputs, footer=True)
        self.button(tr("次へ"), self.check, primary=True, footer=True)

    def update_united_input(self):
        if self.rc7_edition.get() == "united":
            self.united_input.pack(fill="both", expand=True)
        else:
            self.united_input.pack_forget()

    def change_world(self):
        self.update_united_input()
        self.switch_map()

    def refresh_map(self):
        if not self.rc7:
            return
        if self.drawer_motion is not None:
            self.root.after_cancel(self.drawer_motion)
            self.drawer_motion = None
        width, height = self.map_drawer.winfo_width(), self.map_drawer.winfo_height()
        size = (max(1, width - 8), max(1, height - 8))
        if self.drawer_size != size:
            self.map_photos.clear()
            self.drawer_size = size
        self.map_drawer.delete("all")
        self.displayed_edition = self.rc7_edition.get()
        self.map_image(self.displayed_edition, width / 2, height / 2)

    def map_image(self, edition, x, y):
        if edition not in self.map_photos:
            image = ImageOps.contain(self.load_map(edition), self.drawer_size, Image.Resampling.LANCZOS)
            self.map_photos[edition] = ImageTk.PhotoImage(image, master=self.map_drawer)
        return self.map_drawer.create_image(x, y, image=self.map_photos[edition])

    def switch_map(self):
        if not self.rc7:
            return
        edition = self.rc7_edition.get()
        if edition == self.displayed_edition:
            return
        if self.drawer_motion is not None:
            self.root.after_cancel(self.drawer_motion)
        previous = self.displayed_edition
        self.displayed_edition = edition
        self.map_drawer.delete("all")
        width = self.map_drawer.winfo_width()
        center, y = width / 2, self.map_drawer.winfo_height() / 2
        direction = 1 if edition == "united" else -1
        back = self.map_image(previous, center, y)
        incoming = self.map_image(edition, center + direction * width, y)

        def draw(progress):
            self.map_drawer.coords(back, center - direction * width * progress * 0.32, y)
            self.map_drawer.coords(incoming, center + direction * width * (1 - progress), y)

        self.animate("drawer_motion", 0.32, draw, lambda: self.map_drawer.delete(back))

    def enlarge_map(self, _event):
        if not self.rc7:
            return
        edition = self.rc7_edition.get()
        viewer = tk.Toplevel(self.root, bg="#061121")
        viewer.title(tr("W2Cのみ" if edition == "standard" else "Unitedを組み込む"))
        edge = min(1000, self.root.winfo_screenheight() - 110, self.root.winfo_screenwidth() - 80)
        viewer.geometry(f"{edge}x{edge}")
        figure = tk.Label(viewer, bg="#061121")
        figure.pack(fill="both", expand=True)

        def resize(event):
            if min(event.width, event.height) < 16:
                return
            image = ImageOps.contain(self.load_map(edition), (event.width, event.height), Image.Resampling.LANCZOS)
            figure.photo = ImageTk.PhotoImage(image, master=viewer)
            figure.configure(image=figure.photo)

        figure.bind("<Configure>", resize)
        viewer.bind("<Escape>", lambda _: viewer.destroy())
        viewer.transient(self.root)

    def change_language(self, _event):
        set_locale_label(self.language.get())
        (self.show_welcome, self.show_inputs, self.show_world_options)[self.page_step]()

    def get_folder(self, key, title, required=True):
        value = self.paths[key].get().strip()
        if not value and required:
            raise ValueError(tr('{0}を指定してください。', title))
        return checked_folder(value or None)

    def choose_existing_package(self):
        try:
            target = self.get_folder("mw", tr('Most Wanted の導入先'))
            loose = unplaced_package_present(target)
        except (OSError, ValueError) as error:
            messagebox.showerror(tr('導入先を確認'), localized_detail(str(error)), parent=self.root)
            return
        if loose and messagebox.askyesno(
            tr('コピー済みのパックを検出'),
            tr('導入先にまだ配置されていない変換済みパックがあります。\nこのパックを照合し、再変換せずに配置しますか？\n\n「いいえ」で別のパックを選べます。'), parent=self.root,
        ):
            self.use_copied_package(target)
            return
        path = filedialog.askdirectory(parent=self.root, title=tr('変換済みパックのフォルダーを選ぶ'))
        if path:
            self.existing_package = Path(path).resolve()
            self.check()

    def use_copied_package(self, target):
        self.existing_package = target
        self.check()

    def check(self):
        if self.busy:
            return
        try:
            mw = self.get_folder("mw", tr('Most Wanted の導入先'))
            self.mw_reference = (self.get_folder("mw_reference", tr("純正MWの参考元"))
                                 if self.paths["mw_reference"].get().strip()
                                 else None if self.existing_package else mw)
            w2c = None if self.existing_package else self.get_folder("w2c", tr('W2C 2.0.0原本'))
            united = (self.get_folder("united", tr("UnitedクライアントまたはMOD保存先"))
                      if w2c and self.rc7_edition.get() == "united" else None)
        except (OSError, ValueError) as error:
            messagebox.showerror(tr('入力を確認'), localized_detail(str(error)), parent=self.root)
            return
        quality, package = self.quality.get(), self.existing_package
        back = self.show_inputs if package else self.show_world_options
        self.page(3, tr('原本と導入環境の確認'), tr('原本と対象の実行ファイル、必要なMODを照合しています。'))
        bar = ttk.Progressbar(self.content, mode="indeterminate")
        bar.pack(fill="x")
        bar.start(14)

        def task():
            target = check_target(mw)
            source = list(source_rows(w2c, quality)) if w2c else []
            manifest = checked_package(package, in_game=package == mw) if package else None
            native = None
            united_issue = None
            united_files = None
            try:
                mw_target_base(mw)
                if manifest is None or (manifest["targetCore"][STREAM] != RULES["mwInputs"][STREAM]
                                        and not (mw / MANIFEST).is_file()):
                    mw_inputs(mw, self.mw_reference)
            except (OSError, ValueError) as error:
                native = str(error)
            if united:
                try:
                    united_files = find_united_originals(united)
                except (OSError, ValueError) as error:
                    united_issue = str(error)
            storage = None
            if not package:
                try:
                    archives = resource_archives(bundled_component("Carbon"), bundled_component("Undercover"))
                    check_conversion_space(self.output, archives=archives, united_files=united_files)
                except (OSError, ValueError) as error:
                    storage = str(error)
            return (w2c, mw, quality if manifest is None else manifest["quality"], source, target, native,
                    list(runtime_rows(mw, WINDOWS, target=target)), unplaced_package_present(mw), united,
                    united_issue, storage, manifest.get("atmosphere") if manifest else None)

        self.run(task, self.show_checks, back)

    def show_checks(self, result):
        (self.source, self.target, self.selected_quality, source, target, native, runtime,
         loose, self.world_united, united_issue, storage, self.pack_atmosphere) = result
        blockers = [row for row in runtime if row["status"] in ("stop", "action")]
        self.warnings = [row for row in runtime if row["status"] == "warning"]
        bad_source = [row for row in source if row["status"] == "stop"]
        can_export = target["status"] == "ok" and not bad_source and native is None and united_issue is None and storage is None
        self.can_install = can_export and not blockers
        self.page(3, tr('原本と導入環境の確認'), tr('配置に必要な項目を確認してください。対応する導入先なら再検査できます。'), scroll=True)
        self.card("speed.exe", target["detail"], tr('適合') if target["status"] == "ok" else tr('要確認'),
                  ACCENT if target["status"] == "ok" else ERROR)
        if bad_source:
            self.card(f"W2C 2.0.0 · {self.selected_quality}", bad_source[0]["name"] + "\n" + bad_source[0]["detail"],
                      tr('{0}件 要確認', len(bad_source)), ERROR)
        else:
            self.card(f"{tr('変換済みパック') if self.existing_package else 'W2C 2.0.0'} · {self.selected_quality}",
                      tr('ファイルとSHA-256を照合しました。'), tr('確認済み'))
        if native:
            self.card(tr('MWの原本資源'), native, tr('要確認'), ERROR)
        if storage:
            self.card(tr('変換出力先 ※インストールとは別に指定してください'), storage, tr('要確認'), ERROR)
        if native or storage:
            self.button(tr('入力へ戻る'), self.show_inputs)
        if self.world_united:
            self.card("World United", united_issue or tr('ファイルとSHA-256を照合しました。'),
                      tr('要確認') if united_issue else tr('確認済み'), ERROR if united_issue else ACCENT)
        other_blockers = [item for item in blockers if item["name"] != "SunSet"]
        if other_blockers:
            first = other_blockers[0]
            self.card(first["name"], first["detail"], tr('{0}件 要対応', len(other_blockers)), ERROR)
            for item in other_blockers:
                if item.get("url"):
                    self.button(tr('{0} の配布元', item['name']), lambda url=item["url"]: webbrowser.open(url))
        else:
            loader = next(item for item in runtime if item["name"] == "Win32 ASI Loader")
            self.card(tr('Win32 ASIローダー・D3DX'),
                      localized_detail(loader["detail"]) + tr('\nWin32 D3DXを検出しました。'), tr('確認済み'))
            for item in runtime:
                if item["name"] == "Redux 3.04 / NextGenGraphics":
                    self.card(item["name"], item["detail"], tr('確認済み'))
        sunset = next(item for item in runtime if item["name"] == "SunSet")
        self.sunset_ready = sunset["status"] == "ok"
        if not self.sunset_ready:
            self.atmosphere.set(False)
        label = {"ok": tr('導入済み'), "recommend": tr('未導入'), "action": tr('配置前に要対応')}[sunset["status"]]
        self.card(tr('SunSet（導入する場合はTexWizard必須）'), sunset["detail"], label,
                  {"ok": ACCENT, "recommend": WARNING, "action": ERROR}[sunset["status"]])
        if (self.pack_atmosphere is not None if self.existing_package
                else atmosphere_module((UNITED,) if self.world_united else ()).is_file()):
            self.card("W2CMWAtmosphere",
                      tr("SunSetの時刻や天候に合わせて空と雲を描画し、対応する水域では水面も描画します。\nOFFを選んでも、AtmosphereはAddOnsフォルダーに保管されます。"))
            row = tk.Frame(self.content, bg=SURFACE)
            row.pack(anchor="w", pady=(0, 10))
            for text, enabled in (("OFF", False), ("ON", True)):
                ttk.Radiobutton(row, text=text, variable=self.atmosphere, value=enabled,
                                state="normal" if self.sunset_ready or not enabled else "disabled").pack(side="left", padx=(0, 14))
            if not self.sunset_ready:
                self.label(row, tr("ONを選ぶにはSunSetとTexWizardが必要です。"), bg=SURFACE, fg=MUTED, size=9).pack(side="left")
        links = tk.Frame(self.content, bg=SURFACE)
        links.pack(anchor="w", pady=(0, 10))
        ttk.Button(links, text=tr('SunSetの配布元'), command=lambda: webbrowser.open(sunset["url"])).pack(side="left", padx=(0, 10))
        ttk.Button(links, text=tr('TexWizard 1.3の配布元'), command=lambda: webbrowser.open(sunset["texWizardUrl"])).pack(side="left", padx=(0, 10))
        ttk.Button(links, text=tr('SunSetの推奨設定を開く'), command=lambda: os.startfile(SUNSET_PRESET)).pack(side="left")
        if self.existing_package:
            self.button(tr('SunSet・TexWizardを自動セットアップ'), self.setup_sunset)
        shadows = next(item for item in runtime if item["name"] == "ワールドの影")
        self.card(tr(shadows["name"]), shadows["detail"], tr('ゲーム内で確認'), WARNING)
        optional_names = {name for name, *_ in OPTIONAL_GAMEPLAY}
        optional = [item for item in runtime if item["name"] in optional_names]
        self.label(self.content, tr('任意MOD\u3000') + " / ".join(
            f"{item['name']}: {localized_detail(item['detail'])}" for item in optional),
            fg=MUTED, size=9, wraplength=660).pack(fill="x", pady=(0, 10))
        if loose and self.existing_package is None and not blockers and target["status"] == "ok" and native is None:
            self.button(tr('コピー済みパックを配置'), lambda: self.use_copied_package(self.target))
        if self.existing_package and any(self.target.joinpath(name).is_file()
                                         for name in (f"{CONTROL}/transaction.json", SUNSET_TRANSACTION)):
            self.button(tr('中断した配置を復元'), self.recover_placement)
        self.button(tr('戻る'), self.show_inputs if self.existing_package else self.show_world_options, footer=True)
        self.button(tr('再検査'), self.check, footer=True)
        self.button(tr('変更内容を確認'), self.show_plan, primary=True, footer=True,
                    state="normal" if can_export and (not self.existing_package or self.can_install) else "disabled")

    def setup_sunset(self):
        if self.busy:
            return
        self.page(3, tr('SunSetのセットアップ'),
                  tr('各配布元から入手したZIPを選んでください。すでに導入済みのMODは選択を省けます。'))
        catalog = CATALOG["recommendedSunSet"]
        selections = []
        for title, url in (("SunSet 1.15.2", catalog["url"]), (tr('TexWizard_MW.zip（1.3）'), catalog["texWizardUrl"])):
            value = tk.StringVar(master=self.root)
            selections.append(value)
            self.button(tr('{0} の配布元を開く', title), lambda link=url: webbrowser.open(link))
            line = tk.Frame(self.content, bg=SURFACE)
            line.pack(fill="x", pady=(0, 14))
            ttk.Entry(line, textvariable=value).pack(side="left", fill="x", expand=True)

            def browse_zip(selection=value, name=title):
                selected = filedialog.askopenfilename(parent=self.root, title=tr('{0} のZIPを選択', name),
                                                      filetypes=[("ZIP", "*.zip")])
                if selected:
                    selection.set(selected)

            ttk.Button(line, text=tr('ZIPを選択'), command=browse_zip).pack(side="left", padx=(10, 0))
        self.card(tr('配置先と変更内容'), tr('{0}\n不足している描画資源とMODを配置します。新規導入ではW2C用の設定を使います。既存の設定は保持し、必要な場合だけTexWizardにSunSetのパック参照を追加します。ゲームを終了してから進んでください。', self.target))
        reduce_glare = tk.BooleanVar(master=self.root, value=False)
        ttk.Checkbutton(self.content, text=tr('導入済みのSunSetでも白飛びを抑える（Bloomをオフ）'),
                        variable=reduce_glare).pack(anchor="w")

        def apply():
            paths = [Path(v.get().strip()).expanduser() if v.get().strip() else None for v in selections]
            glare = reduce_glare.get()
            self.page(3, tr('SunSetをセットアップ中'), tr('ZIPと導入先の資源を照合し、不足分を配置しています。'))
            self.run(lambda: install_sunset(self.target, *paths, reduce_existing_glare=glare),
                     lambda _: self.check(), self.setup_sunset)

        self.button(tr('戻る'), self.check, footer=True)
        self.button(tr('不足分を配置'), apply, primary=True, footer=True)

    def recover_placement(self):
        if self.busy:
            return
        if not messagebox.askyesno(tr('配置の復元'), tr('中断した配置を記録に従って復元しますか？'), parent=self.root):
            return

        def task():
            require_game_closed()
            with installer_lock(self.target):
                world = recover(self.target)
                return recover(self.target, sunset=True) or world

        self.page(3, tr('配置を復元中'), tr('変更記録と退避データを照合しています。'))
        self.run(task, lambda _: self.check(), self.check)

    def show_plan(self):
        if self.existing_package:
            description = tr('変換済みパックの配置先を確認してください。')
        else:
            description = tr('変換済みパックを出力します。ゲームへの配置は変換完了後に選べます。')
        self.page(4, tr('変更内容を確認'), description, scroll=True)
        if not self.existing_package:
            edition = tr("Unitedを組み込む" if self.world_united else "W2Cのみ")
            self.card(tr("ワールド構成"), edition)
            included = [owner for owner in ("Carbon", "Undercover") if bundled_component(owner)]
            if included:
                self.card(tr("同梱の追加資源"), " / ".join(included))
            self.card(tr("変換出力先 ※インストールとは別に指定してください"), str(self.output))
        if self.warnings:
            details = "\n".join(f"{item['name']}　{item['detail']}" + (" " + ", ".join(item["missing"]) if item.get("missing") else "")
                                for item in self.warnings)
            self.card(tr('検出したMODの設定'), details, tr('手動確認'), WARNING)
        else:
            self.card(tr('配置先と復元情報'), tr('{0}\n退避先は {2}/originals と {4}/rollback。', self.target, None, CONTROL, None, CONTROL), tr('配置時'))
        self.button(tr('戻る'), self.check, footer=True)
        self.button(tr('パックを配置') if self.existing_package else tr('ローカル変換を開始'),
                    self.begin, primary=True, footer=True)

    def confirm_placement(self):
        names = "\n".join((*CORE, tr('改造済みの場合は {0} も退避・置換', STREAM),
                            ASI, SETTINGS, MANIFEST, tr('{0}/generations/（ワールドパック）', CONTROL)))
        return messagebox.askyesno(tr('配置先を確認'), tr('{0}\n\n{2}\n\n変更前のファイルは {4} 内に退避されます。ゲームを閉じて続行してください。', self.target, None, names, None, CONTROL),
                                  parent=self.root)

    def select_install_atmosphere(self, available):
        self.install_atmosphere = None
        if available is None:
            return True
        if sunset_row(self.target, WINDOWS)["status"] != "ok":
            self.install_atmosphere = False
            return True
        chosen = messagebox.askyesnocancel(
            "W2CMWAtmosphere",
            tr("導入先のSunSetを確認しました。Atmosphereを有効にしますか？\n「はい」ON / 「いいえ」OFF（AddOnsに保管）"),
            parent=self.root, default=messagebox.YES if available else messagebox.NO)
        self.install_atmosphere = chosen
        return chosen is not None

    def place_exported(self):
        path = filedialog.askdirectory(parent=self.root, title=tr("パックの導入先を選ぶ"), initialdir=self.target)
        if not path:
            return
        target = Path(path).resolve()
        if self.output.is_relative_to(target) or target.is_relative_to(self.output):
            messagebox.showerror(tr("導入先を確認"), tr("変換出力先とゲームの導入先を別のフォルダーにしてください。"), parent=self.root)
            return
        self.target = target
        available = self.result.get("atmosphere") if self.result else self.pack_atmosphere
        if self.select_install_atmosphere(available) and self.confirm_placement():
            self.place()

    def begin(self):
        if self.existing_package:
            self.install_atmosphere = self.atmosphere.get() if self.pack_atmosphere is not None else None
            if not self.confirm_placement():
                return
            self.output = self.existing_package
            self.result = None
            self.place()
            return
        value = self.paths["output"].get().strip()
        if not value:
            messagebox.showerror(tr('出力先を確認'), tr('新しい出力フォルダーを指定してください。'), parent=self.root)
            return
        self.output = Path(value).resolve()
        self.result = None
        self.page(5, tr('ローカル変換中'), tr('検証が終わるまでお待ちください。'))
        self.card(tr('原本の照合'), f"W2C 2.0.0 · {self.selected_quality}", tr('完了'))
        self.stage_text = tk.StringVar(value=tr('変換を準備'))
        label = self.label(self.content, "", bold=True)
        label.configure(textvariable=self.stage_text)
        label.pack(fill="x", pady=10)
        self.bar = ttk.Progressbar(self.content, maximum=100)
        self.bar.pack(fill="x")
        self.cancel_button = self.button(tr('変換を中止'), self.cancel, footer=True)

        def progress(text, percent):
            if self.cancellation.is_set():
                raise ConversionCancelled()
            self.events.put(("progress", (text, percent)))

        def finished(result):
            self.result = result
            self.complete()

        atmosphere = self.atmosphere.get()
        self.run(lambda: convert(self.source, self.target, self.selected_quality, self.output,
                                 united=self.world_united, atmosphere=atmosphere, mw_reference=self.mw_reference, progress=progress),
                 finished, self.show_plan, cancellable=True)

    def place(self):
        self.page(5, tr('検証済みパックを配置中'), tr('配置先の状態を再検査し、変更前のファイルを退避してから適用します。'))
        bar = ttk.Progressbar(self.content, mode="indeterminate")
        bar.pack(fill="x")
        bar.start(14)
        language = self.language.get()
        atmosphere = self.install_atmosphere
        self.run(lambda: install(self.output, self.target, language=language, mw_reference=self.mw_reference, atmosphere=atmosphere),
                 lambda _: self.complete(installed=True),
                 lambda: self.complete(placement_failed=True))

    def complete(self, installed=False, placement_failed=False):
        self.page(5, tr('配置が完了しました') if installed else tr('変換済みパックを保存しました（未配置）'),
                  tr('Most Wanted の speed.exe から起動できます。') if installed
                  else tr('パックを配置する場合は、ゲームの導入先を選んでください。'),
                  scroll=self.result is not None)
        if installed:
            self.card(tr('導入先'), str(self.target), tr('配置済み'))
        self.card(tr('ワールドパック'), f"{self.selected_quality}\n{self.output}", tr('検証済み'))
        if self.result:
            summary = self.result["resourceSummary"]
            if summary["carbonTextures"]:
                self.card(tr('Carbon 資源'), tr('空・照明・反射など {1} 種を補いました。', None, len(summary['carbonTextures'])), tr('使用済み'))
            if pursuit := summary["pursuit"]:
                detail = (tr('物理配置 {1}件、専用カメラ {3}シーンを生成。原本モデル欠落 {5}件。', None, format(pursuit['placements'], ','), None, pursuit['cameras'], None, pursuit['missingPlacements']))
                if recovered := pursuit.get("sourceAttributesRecovered"):
                    detail += tr('W2C原本から物理属性を{1}件補完。', None, len(recovered))
                self.card(tr('パースートブレーカーと小物'), detail, tr('生成済み'))
            self.card(tr('MWの料金所'), tr('本体・遮断機・標識など {1}件を復元。', None, summary['mwTolls']['placements']), tr('生成済み'))
            effects = summary["worldEffects"]
            lighting = summary["nightLighting"]
            self.card(tr('ワールドアニメーションと環境エフェクト'),
                      tr('動く構造物 {1}件、テクスチャアニメーション {3}件、環境エフェクト {5}件。\nMWの類似エフェクトで代替 {7}件。資源がなく省略 {9}件。', None, format(summary['worldMotions'], ','), None, format(lighting['textureAnimations'], ','), None, format(effects['placements'], ','), None, format(effects['mwSubstitutes'], ','), None, format(effects['omitted'], ',')),
                      tr('生成済み'))
            if effects["omittedGroups"]:
                self.card(tr('省略された環境エフェクト'),
                          ", ".join(effects["omittedGroups"]), tr('確認'), WARNING)
            self.card(tr('資源の省略'), tr('未解決の地形テクスチャ {1}種、モデルが見つからない配置 {3}件。\nMW資源で動く小物を {5}件復元。別の小物 {7}件は外観のみ再現。動的な当たり判定・破壊は {9}件が未変換です。', None, len(summary['missingTerrainTextures']), None, summary['missingStaticPlacements'], None, format(summary['mwFallbackProps'], ','), None, format(summary['visualPropPlacements'], ','), None, format(summary['unconvertedDynamicPropPlacements'], ',')), tr('確認'), WARNING)
            limits = summary["pendingFeatures"]
            if limits:
                self.card(tr('再現できていない機能'),
                          "\n".join(tr('・') + tr(FEATURE_LIMITATIONS.get(key, key)) for key in limits), tr('未対応'), WARNING)
        if installed:
            self.button(tr('導入先を開く'), lambda: os.startfile(self.target))
        self.button(tr('出力フォルダーを開く'), lambda: os.startfile(self.output))
        if placement_failed:
            self.button(tr('配置を再試行'), self.place, primary=True, footer=True)
        elif not installed:
            self.button(tr('パックの導入先を選ぶ'), self.place_exported, primary=True, footer=True)
        self.button(tr('入力へ戻る'), self.show_inputs, footer=True)
        self.button(tr('閉じる'), self.close, primary=installed, footer=True)

    def run(self, task, success, failure, *, cancellable=False):
        if self.busy:
            return
        self.busy = True
        self.can_cancel = cancellable
        self.cancellation.clear()
        self.on_success = success
        self.on_failure = failure

        def work():
            try:
                self.events.put(("success", task()))
            except ConversionCancelled:
                self.events.put(("cancelled", None))
            except Exception as error:
                self.events.put(("error", str(error)))

        Thread(target=work, daemon=True).start()

    def poll(self):
        try:
            while True:
                event, value = self.events.get_nowait()
                if event == "progress":
                    if not self.cancellation.is_set():
                        self.stage_text.set(localized_detail(value[0]))
                        self.bar.configure(value=value[1])
                    continue
                self.busy = self.can_cancel = False
                if event == "success":
                    self.on_success(value)
                else:
                    if event == "error":
                        messagebox.showerror(tr('処理を完了できませんでした'), localized_detail(value), parent=self.root)
                    self.on_failure()
        except Empty:
            self.root.after(80, self.poll)

    def cancel(self):
        self.cancellation.set()
        self.cancel_button.configure(state="disabled")
        self.stage_text.set(tr('現在の処理が終わり次第、中止します。'))

    def close(self):
        if not self.busy:
            self.root.destroy()
        elif self.can_cancel:
            self.cancel()


def main():
    root = tk.Tk()
    ConverterWindow(root)
    root.mainloop()


if __name__ == "__main__":
    main()
