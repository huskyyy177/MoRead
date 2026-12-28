"""Install the optional, local multilingual E5 retrieval assets."""
from pathlib import Path
import subprocess

here = Path(__file__).resolve().parents[1]
out = here / 'build' / 'research'
out.mkdir(parents=True, exist_ok=True)
base = 'https://huggingface.co/Xenova/multilingual-e5-small/resolve/main/'

for item, name, minimum in [('sentencepiece.bpe.model', 'sentencepiece.bpe.model', 1 << 20),
                            ('onnx/model_quantized.onnx', 'e5-small-int8.onnx', 90 << 20)]:
    path = out / name
    if path.exists() and path.stat().st_size >= minimum:
        continue
    part = path.with_suffix('.download')
    subprocess.run(['curl.exe', '-fsSL', '--max-time', '600', '--retry', '2', base + item,
                    '-o', str(part)], check=True)
    if part.stat().st_size < minimum:
        raise RuntimeError('Incomplete retrieval asset: ' + name)
    part.replace(path)
    print(name, path.stat().st_size)
