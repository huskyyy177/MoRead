"""Build optional CPU recognizers from the bundled PP-OCRv5 graphs.

Requires numpy and protobuf. Only constant FP32 MatMul right operands are
converted. Convolutions, attention scores and model metadata stay intact.
The small protobuf projection preserves all fields it doesn't interpret.
See https://github.com/onnx/onnx/blob/main/onnx/onnx.proto
"""
import argparse
from collections import Counter
from pathlib import Path

import numpy as np
from google.protobuf import descriptor_pb2, descriptor_pool, message_factory


def schema():
    file = descriptor_pb2.FileDescriptorProto(name="ocr.proto", syntax="proto2")
    field = descriptor_pb2.FieldDescriptorProto
    types = {"str": field.TYPE_STRING, "int": field.TYPE_INT64, "bytes": field.TYPE_BYTES}
    def message(name, fields):
        obj = file.message_type.add(name=name)
        for number, key, kind in fields:
            repeated = kind.startswith("*")
            kind = kind.lstrip("*")
            slot = obj.field.add(name=key, number=number, type=types.get(kind, field.TYPE_MESSAGE),
                                 label=field.LABEL_REPEATED if repeated else field.LABEL_OPTIONAL)
            if kind not in types:
                slot.type_name = "." + kind
    message("Version", [(1, "domain", "str"), (2, "version", "int")])
    message("Attribute", [(1, "name", "str"), (3, "i", "int"), (20, "type", "int")])
    message("Node", [(1, "input", "*str"), (2, "output", "*str"), (3, "name", "str"),
                     (4, "op_type", "str"), (5, "attribute", "*Attribute"), (7, "domain", "str")])
    message("Tensor", [(1, "dims", "*int"), (2, "data_type", "int"), (8, "name", "str"),
                       (9, "raw_data", "bytes")])
    message("Graph", [(1, "node", "*Node"), (5, "initializer", "*Tensor")])
    message("Model", [(7, "graph", "Graph"), (8, "opset_import", "*Version")])
    return message_factory.GetMessageClass(descriptor_pool.DescriptorPool().Add(file).message_types_by_name["Model"])


def convert(source, destination):
    model = schema().FromString(source.read_bytes())
    if not any(not x.domain and x.version >= 11 for x in model.opset_import):
        raise ValueError("DynamicQuantizeLinear needs opset 11 or later")
    graph = model.graph
    weights = {t.name: t for t in graph.initializer}
    nodes = list(graph.node)
    uses = Counter(key for node in nodes for key in node.input)
    del graph.node[:]
    count = 0
    for index, node in enumerate(nodes):
        t = weights.get(node.input[1]) if len(node.input) == 2 else None
        if (node.op_type != "MatMul" or node.domain or t is None or t.data_type != 1
                or len(t.dims) != 2 or len(t.raw_data) < 32768
                or uses[t.name] != 1):
            graph.node.append(node)
            continue
        prefix = f"moread_cpu_{index}_"
        matrix = np.frombuffer(t.raw_data, dtype="<f4").reshape(tuple(t.dims))
        if not np.isfinite(matrix).all():
            raise ValueError("Nonfinite weights")
        # Unsigned activations and weights avoid intermediate saturation
        # on older x86 SIMD paths. A scale is stored per output column.
        scale = np.maximum(np.max(np.abs(matrix), axis=0) / 127, np.float32(1.e-12))
        t.raw_data = (np.rint(matrix / scale).clip(-127, 127) + 128).astype("u1").tobytes()
        t.data_type = 2
        graph.initializer.add(name=prefix+"scale", dims=[len(scale)], data_type=1,
                              raw_data=scale.astype("<f4").tobytes())
        graph.initializer.add(name=prefix+"zero", data_type=2, raw_data=b"\x80")
        def op(kind, inputs, outputs):
            return graph.node.add(name=prefix+kind+outputs[0], op_type=kind, input=inputs, output=outputs)
        x, s, z, accum, value, factor = [prefix+k for k in ("x", "s", "z", "accum", "value", "factor")]
        op("DynamicQuantizeLinear", [node.input[0]], [x, s, z])
        op("MatMulInteger", [x, t.name, z, prefix+"zero"], [accum])
        op("Cast", [accum], [value]).attribute.add(name="to", type=2, i=1)
        op("Mul", [s, prefix+"scale"], [factor])
        op("Mul", [value, factor], node.output)
        count += 1
    if not count:
        raise ValueError("No compatible fully connected weights found")
    destination.parent.mkdir(parents=True, exist_ok=True)
    temp = destination.with_suffix(".partial")
    temp.write_bytes(model.SerializeToString())
    temp.replace(destination)
    print(source.name, count, "layers", source.stat().st_size, "->", destination.stat().st_size)


if __name__ == "__main__":
    args = argparse.ArgumentParser()
    args.add_argument("--ocr", type=Path, default=Path(__file__).resolve().parents[1] / "build" / "ocr")
    root = args.parse_args().ocr
    for filename in ("rec.onnx", "en_rec.onnx"):
        convert(root / filename, root / "int8" / filename)
