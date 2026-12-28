"""Prepare the optional CPU question-answering worker from upstream sources.

Run from the same x64 Developer environment used to compile MoRead.
"""
import argparse
from pathlib import Path
from shutil import copyfile
import subprocess
from zipfile import ZipFile

root = Path(__file__).resolve().parents[1]
build = root / 'build'
models = build / 'research'
models.mkdir(parents=True, exist_ok=True)
tag = 'b6500'
sdk = build / ('llama.cpp-' + tag)
qwen = 'https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/'
args = argparse.ArgumentParser()
args.add_argument('--prepare-only', action='store_true')
args.add_argument('--jobs', type=int, default=4)
options = args.parse_args()


def fetch(url, path, size):
    if path.is_file() and path.stat().st_size >= size:
        return
    temporary = path.with_suffix('.download')
    subprocess.run(['curl.exe', '-fsSL', '--max-time', '1200', '--retry', '2', url,
                    '-o', str(temporary)], check=True)
    if temporary.stat().st_size < size:
        raise RuntimeError('Incomplete dependency: ' + str(path))
    temporary.replace(path)


if not (sdk / 'include' / 'llama.h').exists():
    source = build / ('llama.cpp-' + tag + '.zip')
    fetch('https://codeload.github.com/ggml-org/llama.cpp/zip/refs/tags/' + tag, source, 2 << 20)
    with ZipFile(source) as src:
        for entry in src.infolist():
            path = (build / entry.filename).resolve()
            if not path.is_relative_to(sdk.resolve()):
                raise ValueError('Unexpected source path')
            if entry.is_dir() or path.exists():
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(src.read(entry))
copyfile(sdk / 'LICENSE', models / 'llama-LICENSE.txt')
fetch(qwen + 'LICENSE', models / 'Qwen-LICENSE.txt', 1000)
fetch(qwen + 'qwen2.5-0.5b-instruct-q4_k_m.gguf', models / 'qwen2.5-0.5b-instruct-q4_k_m.gguf', 400 << 20)
if not options.prepare_only:
    target = build / 'answer-build'
    subprocess.run(['cmake', '-S', str(root / 'tools' / 'qa'), '-B', str(target),
                    '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DLLAMA_ROOT=' + str(sdk),
                    '-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=' + str(models)], check=True)
    subprocess.run(['cmake', '--build', str(target), '--target', 'moread_answer',
                    '--parallel', str(max(1, options.jobs))], check=True)
