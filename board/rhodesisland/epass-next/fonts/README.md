# epass 共享字体 - 产品字表

`epass-fonts` 包在 host 侧子集化时读取这里的字表,决定思源黑/宋保留哪些字、
FontAwesome 保留哪些图标码点。产物装到设备 `/usr/share/fonts/epass/`。

```
fonts/
├─ charset/          # 思源黑/宋要保留的字 (逐字符; 由 Config.in 列出的文件取并集)
│  ├─ common.txt     #   常用字 + 标点
│  ├─ operators.txt  #   方舟干员名用字
│  ├─ literals.txt   #   drm_app_neo 源码里出现的中日文/全角字面量
│  ├─ anime_games.txt#   二次元游戏角色名用字 (多游戏合辑)
│  └─ body_jp.txt    #   仅思源黑体 SC Regular 追加的日文用字
└─ icons.txt         # FontAwesome/LV_SYMBOL 图标码点 (十六进制, 每行一个)
```

假名 / 各类标点 / 全角等 CJK 排版基础区间由子集脚本固定内建,不用列在这里。

学生资料卡沿用 SC Regular 的字形。包配方单独给 `body` 合并 `body_jp.txt`，包含 JIS X 0208 第一水准汉字（16 至 47 区，按区分行）及角色和声优姓名中的髙、﨑、凜、眞、櫻、澤。Buildroot 的 host Python 可能未编入日文编解码器，因此构建直接读 UTF-8 字表。标题宋体仍只使用公共字表。

更新后在 Buildroot 根目录运行 `make epass-fonts-reconfigure`。将 `output/target/usr/share/fonts/epass/SourceHanSansSC-Regular.otf` 与主程序一起部署，同时同步 PC 模拟器的 `drm_app_neo/font/SourceHanSansSC-Regular.otf`。

无线状态栏使用 `drm_app_neo/src/ui/radio_icons.h` 中的码点。蓝牙标志 U+F294 来自 Font Awesome 7.2.0 Brands 的 `bluetooth-b`，Solid 母本不含该字形。`epass-fonts` 配方在子集化后用 `add_bluetooth.py` 补入该轮廓，其他图标由 Solid 直接裁剪。更新后同时部署 `/usr/share/fonts/epass/Font-Awesome-7-Free-Solid-900.otf` 和主界面。

## 更新字表

`common` / `operators` / `literals` / `icons` 由
`drm_app_neo/tools/font_generate/export_board_charset.py` 从各程序源码
(+ 可选 `character_table.json` 干员表) 重新导出到本目录。换字体、加新 UI 文案 /
新图标后重跑一次并提交,再重建 `epass-fonts` 包即可。

`anime_games.txt` 另从角色库抽取中日文名用字,不覆盖上述导出;主要来源:

- [deepghs/game_characters](https://huggingface.co/datasets/deepghs/game_characters)
  (方舟 / 碧蓝航线 / 蔚蓝档案 / FGO / 原神 / 少前 / 云图 / NIKKE / 无期迷途 / 星穹铁道)
- 绝区零短名: [fcitx5-pinyin-mihoyo](https://github.com/Yukari0201/fcitx5-pinyin-mihoyo) `zenlesszonezero.dict.yaml`
- 蔚蓝档案补充: [BlueArchive-PinyinDictionary](https://github.com/ylhcqN/BlueArchive-PinyinDictionary)

方舟完整干员表仍以 `operators.txt` (`character_table.json`) 为准; `anime_games.txt` 侧重跨游戏补字。
