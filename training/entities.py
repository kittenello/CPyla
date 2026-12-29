import argparse
import json
import math
import statistics
import time
from pathlib import Path

import cv2
import numpy as np
import onnxruntime as ort
from ultralytics import YOLO
from ultralytics.data.utils import IMG_FORMATS, check_det_dataset, img2label_paths


ROOT = Path(__file__).resolve().parents[1]
STOCK = ROOT / "models/mainInGameModel.onnx"
METADATA = json.loads(STOCK.with_suffix(".json").read_text(encoding="utf-8"))
CLASSES = tuple(METADATA["classes"][str(i)] for i in range(len(METADATA["classes"])))
HEIGHT, WIDTH = METADATA["height"], METADATA["width"]
GAME_SIZE = np.array([1920, 1080])


def load_dataset(path):
    data = check_det_dataset(str(path.resolve(strict=True)), autodownload=False)
    if data["names"] != dict(enumerate(CLASSES)) or data.get("kpt_shape") != [1, 3]:
        raise ValueError(f"Expected ordered classes {CLASSES} and kpt_shape: [1, 3]")
    return data


def images_in(data, split):
    sources = data.get(split)
    if not sources:
        raise ValueError(f"The dataset needs a separate {split} split")
    images = []
    for source in sources if isinstance(sources, list) else [sources]:
        path = Path(source)
        if path.is_dir():
            images.extend(p for p in path.rglob("*") if p.is_file())
        else:
            for line in path.read_text(encoding="utf-8-sig").splitlines():
                line = line.strip()
                if line:
                    images.append(path.parent / line if line.startswith("./") else Path(line))
    result = sorted({p.resolve() for p in images if p.suffix.lower().lstrip(".") in IMG_FORMATS})
    if not result:
        raise ValueError(f"No images in {split}")
    return result


def export_model(weights):
    model = YOLO(str(weights), task="pose")
    if model.names != dict(enumerate(CLASSES)) or list(model.model.model[-1].kpt_shape) != [1, 3]:
        raise ValueError("The checkpoint does not match the CPyla entity classes and ground point")
    output = Path(model.export(format="onnx", imgsz=(HEIGHT, WIDTH), opset=17, batch=1,
                               dynamic=False, simplify=False, device="cpu", nms=None))
    model_session(output, "cpu", 4)
    return output.resolve()


def train(args, data):
    from torch.cuda import is_available

    splits = check_splits(data)
    for split, images in splits.items():
        labels = load_labels(images)
        if not any(labels):
            raise ValueError(f"No labeled entities in the {split} split")
    device = args.device if args.device is not None else "0" if is_available() else "cpu"
    output = args.output.resolve()
    weights = Path(args.weights)
    if not weights.exists() and weights.name == args.weights and weights.name in {
        "yolo26n-pose.pt", "yolo26s-pose.pt", "yolo26m-pose.pt"
    }:
        weights = output / "pretrained" / weights.name
        weights.parent.mkdir(parents=True, exist_ok=True)
    model = YOLO(str(weights), task="pose")
    model.train(data=str(args.data.resolve()), epochs=args.epochs, device=device, batch=args.batch,
                imgsz=WIDTH, rect=True, workers=args.workers, project=str(output),
                name=Path(args.weights).stem, seed=0, fliplr=0.5 if data.get("flip_idx") == [0] else 0)
    print(f"CPyla ONNX: {export_model(Path(model.trainer.best))}")


def check_splits(data):
    splits = {}
    seen = set()
    for split in ("train", "val", "test"):
        images = images_in(data, split)
        if seen.intersection(images):
            raise ValueError("An image is shared between train, val or test")
        seen.update(images)
        splits[split] = images
    return splits


def model_session(path, device, threads):
    provider = {"cpu": "CPUExecutionProvider", "directml": "DmlExecutionProvider"}[device]
    if provider not in ort.get_available_providers():
        raise ValueError(f"{provider} is unavailable in this ONNX Runtime installation")
    options = ort.SessionOptions()
    options.intra_op_num_threads = threads if device == "cpu" else 1
    options.inter_op_num_threads = 1
    options.add_session_config_entry("session.intra_op.allow_spinning", "0")
    if device == "directml":
        options.enable_mem_pattern = False
        options.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    session = ort.InferenceSession(str(path), options, providers=[provider])
    if session.get_providers()[0] != provider:
        raise ValueError(f"Could not initialize {provider} for {path}")
    inputs = [(x.name, x.type, x.shape) for x in session.get_inputs()]
    outputs = [(x.name, x.type, x.shape) for x in session.get_outputs()]
    if inputs != [("images", "tensor(float)", [1, 3, HEIGHT, WIDTH])] or outputs != [
        ("output0", "tensor(float)", [1, len(CLASSES) + 7, 5040])
    ]:
        raise ValueError(f"Incompatible CPyla tensor signature in {path}: {inputs}, {outputs}")
    return session


def read_labels(path):
    annotations = []
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        if not line.strip():
            continue
        cls, x, y, w, h, px, py, visible = map(float, line.split())
        if not (cls.is_integer() and 0 <= cls < len(CLASSES) and 0 < w <= 1 and 0 < h <= 1
                and all(0 <= z <= 1 for z in (x, y, px, py)) and visible in (0, 1, 2)):
            raise ValueError(f"Invalid pose label in {path}: {line}")
        annotations.append((int(cls), np.array([x - w / 2, y - h / 2, x + w / 2, y + h / 2]),
                            np.array([px, py]) if visible == 2 else None))
    return annotations


def load_labels(images):
    return [read_labels(Path(path)) for path in img2label_paths([str(image) for image in images])]


def prepare(path):
    frame = cv2.imdecode(np.fromfile(path, dtype=np.uint8), cv2.IMREAD_COLOR)
    if frame is None:
        raise ValueError(f"Unreadable image: {path}")
    h, w = frame.shape[:2]
    scale = min(WIDTH / w, HEIGHT / h)
    rw, rh = (math.floor(w * scale + .5), math.floor(h * scale + .5))
    x, y = (WIDTH - rw) // 2, (HEIGHT - rh) // 2
    padded = np.full((HEIGHT, WIDTH, 3), 114, dtype=np.uint8)
    padded[y:y + rh, x:x + rw] = cv2.resize(frame, (rw, rh))[:, :, ::-1]
    tensor = np.ascontiguousarray(padded.transpose(2, 0, 1)[None], dtype=np.float32)
    return tensor / np.float32(255), np.array([x, y]), np.array([rw, rh])


def overlaps(box, other):
    intersection = np.maximum(0, np.minimum(box[2:], other[2:]) - np.maximum(box[:2], other[:2])).prod()
    return intersection / ((box[2:] - box[:2]).prod() + (other[2:] - other[:2]).prod() - intersection)


def predictions(output, offset, size, confidence):
    rows = output[0].T
    scores = rows[:, 4:4 + len(CLASSES)]
    classes = scores.argmax(axis=1)
    best = scores[np.arange(len(scores)), classes]
    accepted = []
    for index in np.argsort(-best, kind="stable"):
        if not confidence <= best[index] <= 1:
            continue
        row, cls = rows[index], int(classes[index])
        lo = (row[:2] - row[2:4] / 2 - offset) / size
        hi = (row[:2] + row[2:4] / 2 - offset) / size
        if not (np.all(hi > lo) and np.all(lo > -1) and np.all(hi < 2)):
            continue
        box = np.concatenate((lo, hi))
        if any(c == cls and overlaps(box, other) > .6 for c, other, _ in accepted):
            continue
        point = (row[-3:-1] - offset) / size
        if not (row[-1] >= .45 and np.all(point >= lo) and np.all(point < hi)):
            bottom = hi * GAME_SIZE
            width, height = (hi - lo) * GAME_SIZE
            point = (bottom - [width / 2, min(width * .4, height * .25)]) / GAME_SIZE
        accepted.append((cls, box, point))
    return accepted


def percentile95(values):
    return round(sorted(values)[math.ceil(.95 * len(values)) - 1], 3) if values else None


def evaluate(path, images, labels, args):
    session = model_session(path, args.device, args.threads)
    counts = [dict(tp=0, fp=0, fn=0) for _ in CLASSES]
    errors = [[] for _ in CLASSES]
    times = []
    first, *_ = prepare(images[0])
    for _ in range(10):
        session.run(["output0"], {"images": first})
    for image, truth in zip(images, labels):
        tensor, offset, size = prepare(image)
        prepared = time.perf_counter()
        output, = session.run(["output0"], {"images": tensor})
        times.append((time.perf_counter() - prepared) * 1000)
        detected = predictions(output, offset, size, args.confidence)
        remaining = list(truth)
        for cls, box, point in detected:
            same_class = ((overlaps(box, b), i) for i, (c, b, _) in enumerate(remaining) if c == cls)
            iou, index = max(same_class, default=(0, -1))
            if iou < .5:
                counts[cls]["fp"] += 1
                continue
            counts[cls]["tp"] += 1
            _, _, target = remaining.pop(index)
            if target is not None:
                errors[cls].append(float(np.linalg.norm((point - target) * GAME_SIZE)))
        for cls, _, _ in remaining:
            counts[cls]["fn"] += 1
    by_class = {}
    for name, count, distances in zip(CLASSES, counts, errors):
        tp, fp, fn = count["tp"], count["fp"], count["fn"]
        by_class[name] = {**count, "precision": tp / (tp + fp) if tp + fp else None,
                          "recall": tp / (tp + fn) if tp + fn else None,
                          "ground_point_samples": len(distances),
                          "ground_point_p95_px_at_1080p": percentile95(distances)}
    return {"model": str(path), "providers": session.get_providers(), "input": [HEIGHT, WIDTH],
            "inference_p50_ms": round(statistics.median(times), 3),
            "inference_p95_ms": percentile95(times), "classes": by_class}


def compare(args, data):
    images = check_splits(data)["test"]
    labels = load_labels(images)
    if not any(labels):
        raise ValueError("No labeled entities in the test split")
    report = {"frames": len(images), "confidence": args.confidence, "cpu_threads": args.threads,
              "results": [evaluate(path.resolve(strict=True), images, labels, args)
                          for path in (STOCK, *args.candidates)]}
    print(json.dumps(report, indent=2))


def main():
    parser = argparse.ArgumentParser(description="Train and compare CPyla entity pose models.")
    commands = parser.add_subparsers(dest="command", required=True)
    training = commands.add_parser("train")
    training.add_argument("data", type=Path)
    training.add_argument("--weights", default="yolo26n-pose.pt")
    training.add_argument("--epochs", type=int, default=30)
    training.add_argument("--batch", type=int, default=8)
    training.add_argument("--workers", type=int, default=0)
    training.add_argument("--device")
    training.add_argument("--output", type=Path, default=ROOT / "build/entity-training")
    comparison = commands.add_parser("compare")
    comparison.add_argument("data", type=Path)
    comparison.add_argument("candidates", type=Path, nargs="*")
    comparison.add_argument("--device", choices=("cpu", "directml"), default="cpu")
    comparison.add_argument("--threads", type=int, default=4)
    comparison.add_argument("--confidence", type=float, default=.55)
    args = parser.parse_args()
    if args.command == "compare" and not (0 <= args.confidence <= 1 and args.threads >= 1):
        parser.error("confidence must be in [0, 1] and threads must be positive")
    try:
        data = load_dataset(args.data)
        (train if args.command == "train" else compare)(args, data)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
