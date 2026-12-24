# 第三方组件与数据

墨阅 MoRead 的应用代码采用 [GPL v3](../LICENSE)。启用 MuPDF 的构建同时包含采用 [AGPL v3](AGPL-3.0.txt) 的组件。两项许可的第 13 条说明了组合使用时的条件。再发布二进制时须同时履行相应条款，包括为接收者提供对应源代码。请保留组件许可、版权声明以及修改说明。Windows 源码包包含应用代码、词典构建脚本和原生组件的构建规则。下表给出这版依赖的上游源码位置。

## 阅读与界面

| 组件 | 本版用途与许可 | 上游源码 |
| --- | --- | --- |
| Qt 6.8.3 | Core、Gui、Quick、QML、Controls、Network、SQL、XML、SVG、PDF、Image Formats 等动态库和插件，依各模块可用的开源许可分发。Qt PDF 使用 PDFium，Qt SQLite 插件提供本地数据库。 | [Qt 6.8.3 源码](https://download.qt.io/archive/qt/6.8/6.8.3/submodules/) · [Qt 许可](https://doc.qt.io/qt-6/licensing.html) · [Qt 第三方声明](https://doc.qt.io/qt-6/licenses-used-in-qt.html) |
| MuPDF 1.28.6 | © Artifex Software, Inc. 及贡献者。采用 [AGPL v3](AGPL-3.0.txt)。原生 C API 用于 PDF 批注、图层、表单、页面渲染及 XPS/OXPS 按需绘制。 | [MuPDF](https://github.com/ArtifexSoftware/mupdf/tree/1.28.6) · [原生 SDK 的打包项目](https://github.com/pymupdf/PyMuPDF/tree/2.1) |
| Lucide | SVG 图标路径，由脚本整理为 QML，见 [ISC 及上游图标声明](licenses/Lucide.txt)。 | [Lucide](https://github.com/lucide-icons/lucide) |
| ECDICT | © 2025 Linwei，[MIT](licenses/ECDICT.txt)。英汉翻译、音标与常见变形取自公开 CSV。 | [ECDICT](https://github.com/skywind3000/ECDICT) |

本版的 `English.lex` 由 [make_lexicon.py](../scripts/make_lexicon.py) 筛选、合并词形并排序生成，含 768,186 个英汉词条、301 个额外词形入口及 606,865 个汉英反查入口。原始 CSV 里的许多变形已作为词头保留。只收录文字，不含录音。词义和音标可能有误，专业译法请以相应学科资料为准。随软件提供的 20 条学术简释和 8 本演示书由项目提供。

## 文字识别、翻译和 PDF 扩展

| 组件 | 本版用途与许可 | 上游发布及源码 |
| --- | --- | --- |
| PaddleOCR PP-OCRv5 mobile | 检测、中英混合识别、英文识别模型及字符表。[Apache 2.0](licenses/Apache-2.0.txt)。ONNX 模型由 RapidAI 转换，墨阅按原始文件分发并缩短文件名 | [PaddleOCR](https://github.com/PaddlePaddle/PaddleOCR/tree/release/3.3) · [RapidOCR](https://github.com/RapidAI/RapidOCR) · [模型 v3.10.0](https://www.modelscope.cn/models/RapidAI/RapidOCR/files?Revision=v3.10.0) · [对应文件](../scripts/build-ocr.ps1) |
| ONNX Runtime CPU 1.23.2 | Microsoft，MIT。发行包 `ocr` 目录附 LICENSE、ThirdPartyNotices.txt 和 Privacy.md。程序在建立模型会话前关闭运行时遥测 | [源码及 Windows 分发](https://github.com/microsoft/onnxruntime/releases/tag/v1.23.2) |
| Tesseract GlyphLessFont | 仅在导出可搜索 PDF 时嵌入空白字体，来自 Tesseract 5.5.2 的 `tessdata/pdf.ttf`，未修改。[Apache 2.0](licenses/Apache-2.0.txt) | [上游字体](https://github.com/tesseract-ocr/tesseract/blob/5.5.2/tessdata/pdf.ttf) |
| OPUS-MT 英中、中英模型 | 由 Jörg Tiedemann、Santhosh Thottingal 等人提供。Argos Translate 1.9 的双向模型与分词器，[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)。随附原始模型说明和元数据，未包含单独的断句模型 | [OPUS-MT](https://github.com/Helsinki-NLP/Opus-MT) · [Argos 包索引](https://github.com/argosopentech/argospm-index) · [引用和许可](licenses/Translation.txt) |
| CTranslate2 4.9.4、oneDNN 3.8.1、SentencePiece 0.2.1 | 本地翻译推理、CPU 计算和分词。MIT 及 Apache 2.0 等，含 cpu_features、spdlog 和其他组件的[版权声明](licenses/Translation.txt) | [CTranslate2](https://github.com/OpenNMT/CTranslate2/tree/v4.9.4) · [oneDNN](https://github.com/oneapi-src/oneDNN/tree/v3.8.1) · [SentencePiece](https://github.com/google/sentencepiece/tree/v0.2.1) · [构建脚本](../scripts/build-translation.ps1) |
| PDFium chromium/8230、V8 和 XFA | 单独的页面对象与交互表单进程。PDFium 和 V8 采用 BSD 风格许可，预构建包的完整组件声明位于发行包的 `licenses/PDFium` | [PDFium](https://pdfium.googlesource.com/pdfium/) · [Windows x64 构建包](https://github.com/bblanchon/pdfium-binaries/releases/tag/chromium%2F8230) |
| 7-Zip 26.06 | © Igor Pavlov 及贡献者。通过单独的动态库读取漫画。GNU LGPL 及部分文件的 BSD 条款，RAR 解码同时受 unRAR 限制。发行包 `licenses/7-Zip` 附 License.txt、copying.txt、unRarLicense.txt | [源代码](https://github.com/ip7z/7zip/releases/tag/26.06) · [构建脚本](../scripts/build-comics.ps1) |

`examples/Coastal-Field-Guide.pdf`、`examples/Estuary.cbr` 和 `tests/data/field-notes.djvu` 的示例文字和插图为本项目制作。PDF 互操作样例由 ReportLab、pypdf 等独立工具生成，测试文档中的作者、签注和会员字段均为演示内容。阅读器运行时无需这些工具。

## 可选原生格式库

Windows 构建脚本 [build-formats.ps1](../scripts/build-formats.ps1) 列出源包地址与编译开关。[engines/CMakeLists.txt](../scripts/engines/CMakeLists.txt) 说明 DLL 导出、头文件的导入声明、组件裁剪和静态压缩库的构建方式。Linux 和 macOS 的可选库取自构建环境。

| 组件 | 界面或格式 | 许可与源码 |
| --- | --- | --- |
| libmobi 0.12 | MOBI、KF8，Windows 版裁剪了 DRM 模块 | [LGPL v3](licenses/libmobi-LGPL-3.0.txt) · [源码](https://github.com/bfabiszewski/libmobi/releases/tag/v0.12) |
| libmspack 0.12alpha | CHM 只读 | [LGPL v2.1](licenses/libmspack.txt) · [源码](https://deb.debian.org/debian/pool/main/libm/libmspack/libmspack_0.12.orig.tar.gz) |
| DjVuLibre 3.5.30.1 | DjVu 图像、已有文字层及分离式图书 | [GPL v2 或后续版本](licenses/DjVuLibre.txt) · [版权说明](licenses/DjVuLibre-COPYRIGHT.txt) · [源码](https://deb.debian.org/debian/pool/main/d/djvulibre/djvulibre_3.5.30.1.orig.tar.xz) |
| libarchive 3.8.12 | CBR、CB7 的备用解码器 | [许可与声明](licenses/libarchive.txt) · [源码](https://github.com/libarchive/libarchive/releases/tag/v3.8.12) |
| liblzma 5.8.5 | 漫画压缩数据 | [0BSD](licenses/liblzma.txt) · [XZ Utils 声明](licenses/XZ-Utils.txt) · [源码](https://github.com/tukaani-project/xz/releases/tag/v5.8.5) |
| zlib 1.3.2 | libarchive 的压缩支持。应用另通过 Windows Qt 模块或系统 zlib 读取容器、词典。 | [许可](licenses/zlib.txt) · [源码](https://zlib.net/fossils/zlib-1.3.2.tar.gz) |
| bzip2 1.0.8 | 漫画压缩数据 | [许可](licenses/bzip2.txt) · [源码](https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz) |

另附 [libarchive 部分解码组件及 libmobi 内置 miniz 的版权声明](licenses/codec-notices.txt)。Windows 可再发行的 Visual C++ 运行时及图形支持文件依各自许可提供，详见 [Microsoft 可再发行文件说明](https://learn.microsoft.com/visualstudio/releases/2022/redistribution)。应用不要求安装 Python，也不调用 Python 来打开书籍。
