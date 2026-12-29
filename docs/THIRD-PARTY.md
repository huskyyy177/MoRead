# 第三方组件与数据

墨阅 MoRead 的应用代码采用 [GPL v3](../LICENSE)。启用 MuPDF 的构建同时包含采用 [AGPL v3](AGPL-3.0.txt) 的组件。两项许可的第 13 条说明了组合使用时的条件。再发布二进制时须同时履行相应条款，包括为接收者提供对应源代码。请保留组件许可、版权声明以及修改说明。Windows 源码包包含应用代码、词典构建脚本和原生组件的构建规则。下表给出这版依赖的上游源码位置。

Lite 与完整版共用这份声明。Lite 不包含 OCR、版面分析、翻译、向量检索或问答所用的模型和推理运行库。它保留词典、格式库、PDF 处理、文档检查及归档验证组件。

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
| PaddleOCR PP-OCRv5 mobile | 检测、中英混合识别、英文识别模型及字符表。[Apache 2.0](licenses/Apache-2.0.txt)。ONNX 模型由 RapidAI 转换。保留原始模型，另以 quantize-ocr.py 生成部分矩阵动态量化的 INT8 识别器 | [PaddleOCR](https://github.com/PaddlePaddle/PaddleOCR/tree/release/3.3) · [RapidOCR](https://github.com/RapidAI/RapidOCR) · [模型 v3.10.0](https://www.modelscope.cn/models/RapidAI/RapidOCR/files?Revision=v3.10.0) · [对应文件](../scripts/build-ocr.ps1) |
| PaddleOCR 文档分析 | PP-DocLayoutV3、SLANet_plus、PP-LCNet、UVDoc 与 PP-OCRv5_server_rec 的 ONNX 模型。PP-FormulaNet Plus S 使用分离的编码器、解码器与词表，附 ocr/structure/LICENSE | [模型清单和下载来源](../scripts/build-structure.ps1) · [PaddlePaddle](https://huggingface.co/PaddlePaddle) · [公式模型](https://huggingface.co/m92/pp-formulanet-plus-s-onnx) |
| DirectML 1.15.4、ONNX Runtime DirectML 1.23.0 | 可选 Windows 推理后端。许可与组件声明见 ocr/dml/ 下的 LICENSE、DirectML-LICENSE.txt 与两份第三方声明 | [运行库来源](../scripts/build-directml.ps1) |
| veraPDF CLI 1.30.4、Azul Zulu JRE 21.0.13.1 | 独立 PDF/A 与 PDF/UA 验证进程。Java 运行时各模块许可位于 validation/jre/legal。ECJ 只用于构建验证适配器 | [验证器](https://github.com/veraPDF/veraPDF-apps) · [OpenJDK](https://github.com/openjdk/jdk21u) · [构建脚本](../scripts/build-pdfa.ps1) |
| ONNX Runtime CPU 1.23.2 | Microsoft，MIT。发行包 `ocr` 目录附 LICENSE、ThirdPartyNotices.txt 和 Privacy.md。程序在建立模型会话前关闭运行时遥测 | [源码及 Windows 分发](https://github.com/microsoft/onnxruntime/releases/tag/v1.23.2) |
| Tesseract GlyphLessFont | 仅在导出可搜索 PDF 时嵌入空白字体，来自 Tesseract 5.5.2 的 `tessdata/pdf.ttf`，未修改。[Apache 2.0](licenses/Apache-2.0.txt) | [上游字体](https://github.com/tesseract-ocr/tesseract/blob/5.5.2/tessdata/pdf.ttf) |
| OPUS-MT 英中、中英模型 | 由 Jörg Tiedemann、Santhosh Thottingal 等人提供。Argos Translate 1.9 的双向模型与分词器，[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)。随附原始模型说明和元数据，未包含单独的断句模型 | [OPUS-MT](https://github.com/Helsinki-NLP/Opus-MT) · [Argos 包索引](https://github.com/argosopentech/argospm-index) · [引用和许可](licenses/Translation.txt) |
| CTranslate2 4.9.4、oneDNN 3.8.1、SentencePiece 0.2.1 | 本地翻译推理、CPU 计算和分词。MIT 及 Apache 2.0 等，含 cpu_features、spdlog 和其他组件的[版权声明](licenses/Translation.txt) | [CTranslate2](https://github.com/OpenNMT/CTranslate2/tree/v4.9.4) · [oneDNN](https://github.com/oneapi-src/oneDNN/tree/v3.8.1) · [SentencePiece](https://github.com/google/sentencepiece/tree/v0.2.1) · [构建脚本](../scripts/build-translation.ps1) |
| PDFium chromium/8230、V8 和 XFA | 单独的页面对象与交互表单进程。PDFium 和 V8 采用 BSD 风格许可，预构建包的完整组件声明位于发行包的 `licenses/PDFium` | [PDFium](https://pdfium.googlesource.com/pdfium/) · [Windows x64 构建包](https://github.com/bblanchon/pdfium-binaries/releases/tag/chromium%2F8230) |
| 7-Zip 26.06 | © Igor Pavlov 及贡献者。通过单独的动态库读取漫画。GNU LGPL 及部分文件的 BSD 条款，RAR 解码同时受 unRAR 限制。发行包 `licenses/7-Zip` 附 License.txt、copying.txt、unRarLicense.txt | [源代码](https://github.com/ip7z/7zip/releases/tag/26.06) · [构建脚本](../scripts/build-comics.ps1) |

`examples/Coastal-Field-Guide.pdf`、`examples/Estuary.cbr` 和 `tests/data/field-notes.djvu` 的示例文字和插图为本项目制作。PDF 互操作样例由 ReportLab、pypdf 等独立工具生成，测试文档中的作者、签注和会员字段均为演示内容。阅读器运行时无需这些工具。

`examples/Harbor-Record.pdf` 使用 MuPDF 随附的 Droid Sans Fallback 字形子集，字体采用 [Apache 2.0](licenses/Apache-2.0.txt)。[生成脚本](../tools/make_archive_example.py)仅嵌入示例使用的字形。[专色样张](../examples/Spot-Colors.pdf)由[对应脚本](../tools/make_ink_example.py)生成，引用 PDF 标准字体名。文档检查与研读样本包含人为设计的遮挡、疑似指令与虚构数据。

原生归档可按用户选择，把 MuPDF 内附的 Nimbus Sans、Nimbus Roman 和 Nimbus Mono PS 兼容字体嵌入 PDF。上游项目是 [URW Base 35](https://github.com/ArtifexSoftware/urw-base35-fonts)。字体的许可和文档嵌入例外见[上游许可说明](https://github.com/ArtifexSoftware/urw-base35-fonts/blob/master/LICENSE)与 [AGPL v3](AGPL-3.0.txt)。

## 本地检索与问答

| 组件 | 使用方式及随附声明 | 来源 |
| --- | --- | --- |
| multilingual-e5-small | 量化的 ONNX 词向量模型与 SentencePiece 分词数据，用于多语种段落检索。附 [MIT 许可](licenses/E5-MIT.txt) | [原始模型](https://huggingface.co/intfloat/multilingual-e5-small) · [ONNX 版本](https://huggingface.co/Xenova/multilingual-e5-small) · [构建脚本](../scripts/build-research.py) |
| llama.cpp b6500 | 问答工作进程中的 CPU 推理库，发行包附 `research/llama-LICENSE.txt` | [源码](https://github.com/ggml-org/llama.cpp/tree/b6500) · [构建脚本](../scripts/build-qa.py) |
| Qwen2.5-0.5B-Instruct-GGUF | 使用上游 Q4_K_M 模型回答用户基于选定摘录提出的问题。附 `research/Qwen-LICENSE.txt` | [Qwen 模型](https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF) |

## EPUB 原书排版、文档检查与长期签名验证

| 组件 | 本版用途与许可 | 上游源码或分发页 |
| --- | --- | --- |
| Microsoft.Web.WebView2 1.0.3537.50 | EPUB 原书排版使用 SDK 的静态加载程序。SDK 许可与通知在 `licenses/WebView2`。系统安装的 Microsoft Edge WebView2 Runtime 单独提供。 | [SDK](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.3537.50) · [运行库](https://developer.microsoft.com/microsoft-edge/webview2/) |
| CPython 3.14.6 x64 | 独立的 Windows 嵌入式运行库，采用 PSF 许可。见 `document/runtime/LICENSE.txt` 及 `licenses/Document/CPython.txt`。 | [CPython](https://github.com/python/cpython/tree/v3.14.6) |
| pyHanko 0.38.2、pyhanko-certvalidator 0.33.2 | PDF 证据链、AdES 历史验证、证书路径、吊销信息与文档时间戳增量写入。MIT 许可，另附 PyPDF2 声明。 | [pyHanko](https://github.com/MatthiasValvekens/pyHanko) · [pyhanko-certvalidator](https://github.com/MatthiasValvekens/pyHanko-certvalidator) |
| cryptography 51.0.1、asn1crypto 1.5.1、oscrypto 1.3.0、cffi 2.1.1 | 签名验证依赖。cryptography 使用 Apache 2.0 或 BSD 许可，其余组件的条款以随附的原始许可为准。 | [cryptography](https://github.com/pyca/cryptography) · [asn1crypto](https://github.com/wbond/asn1crypto) · [oscrypto](https://github.com/wbond/oscrypto) · [cffi](https://github.com/python-cffi/cffi) |
| PyMuPDF 2.1、MuPDF 1.28.6 | 文档检查进程内的 PDF 对象分析、分色、渲染与原生 PDF 副本生成，含 [AGPL v3](AGPL-3.0.txt) 条款 | [PyMuPDF](https://github.com/pymupdf/PyMuPDF/tree/2.1) · [MuPDF](https://github.com/ArtifexSoftware/mupdf/tree/1.28.6) |
| Pillow 13.0.0 | 图像处理和通过 ImageCms 进行的 ICC 预览 | [Pillow](https://github.com/python-pillow/Pillow) |
| lxml 6.2.1、tinycss2 1.4.0、cssselect2 0.8.0 | XML、HTML、样式表与选择器处理 | [lxml](https://github.com/lxml/lxml) · [tinycss2](https://github.com/Kozea/tinycss2) · [cssselect2](https://github.com/Kozea/cssselect2) |
| msoffcrypto-tool 5.4.2、olefile 0.47 | 用用户提供的口令打开支持的加密 OOXML 容器 | [msoffcrypto-tool](https://github.com/nolze/msoffcrypto-tool) · [olefile](https://github.com/decalage2/olefile) |

便携版 `licenses/Document` 收录所用依赖的上游许可文件。源码包的 [document-wheels.json](../scripts/document-wheels.json) 记录构建依赖的版本与获取地址，其中包含开发用组件。部署脚本只复制隔离运行库和所需脚本。Windows 个人证书签名和签名时间戳由系统的 CryptoAPI 处理。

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

另附 [libarchive 部分解码组件及 libmobi 内置 miniz 的版权声明](licenses/codec-notices.txt)。Windows 可再发行的 Visual C++ 运行时及图形支持文件依各自许可提供，详见 [Microsoft 可再发行文件说明](https://learn.microsoft.com/visualstudio/releases/2022/redistribution)。应用不要求系统安装 Python。常规阅读使用原生组件，整份 PDF 长期验证与归档时间戳操作调用随包的独立运行库。
