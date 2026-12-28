"""Create the small read-only import tree used inside a per-book AppContainer."""
from pathlib import Path
from shutil import copyfile
from zipfile import ZipFile, ZIP_STORED

base = Path(__file__).resolve().parents[1] / 'build' / 'document'
packages = base / 'packages'
out = base / 'runtime'
out.mkdir(exist_ok=True)
for path in base.iterdir():
    if path.is_file() and path.suffix in {'.pyd', '.dll', '.zip', '.txt', '.exe'} and path.name != 'pythonw.exe':
        copyfile(path, out / path.name)
(out / 'python314._pth').write_text('python314.zip\n.\nlib\nmodules.zip\n','ascii')
# Native extensions must stay on disk. The optional PyMuPDF LLM, ONNX
# layout, CLI and scientific computing stacks are not used by this worker.
omit = {'numpy','numpy.libs','networkx','onnxruntime','pymupdf4llm','onnx','google','sympy','flatbuffers','bin','pip'}
with ZipFile(out / 'modules.zip','w', compression=ZIP_STORED) as archive:
    for path in packages.rglob('*'):
        if not path.is_file(): continue
        rel = path.relative_to(packages)
        root = rel.parts[0]
        if root in omit or '__pycache__' in rel.parts or path.suffix in {'.pyi','.pyc','.pxd','.pxi'}: continue
        if root.endswith(('.data','.dist-info')):
            if 'license' not in path.name.lower() and 'copying' not in path.name.lower() and 'notice' not in path.name.lower(): continue
        if root == 'pymupdf' and (len(rel.parts)>2 or path.suffix not in {'.pyd','.dll','.py'}): continue
        if root in {'docx','lxml','PIL','cryptography','pymupdf','aiohttp','multidict','frozenlist','yarl','propcache','charset_normalizer','cffi'} or path.suffix in {'.pyd','.dll'}:
            if root == 'lxml' and len(rel.parts)>2: continue
            dest = out / 'lib' / rel
            dest.parent.mkdir(exist_ok=True, parents=True)
            copyfile(path, dest)
        else:
            archive.write(path, rel.as_posix())
print(out)
