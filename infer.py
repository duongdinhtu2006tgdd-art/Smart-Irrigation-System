import time
import numpy as np
import onnxruntime as ort
from PIL import Image

MODEL = "tomato_best.onnx"
IMAGE = "test.jpg"
NAMES = ["NotTomato", "Ripe", "Unripe"]

session = ort.InferenceSession(
    MODEL, providers=["CPUExecutionProvider"]
)
input_name = session.get_inputs()[0].name

im = Image.open(IMAGE).convert("RGB")
w, h = im.size
scale = 224 / min(w, h)
nw, nh = round(w * scale), round(h * scale)
im = im.resize((nw, nh), Image.Resampling.BILINEAR)
left, top = (nw - 224) // 2, (nh - 224) // 2
im = im.crop((left, top, left + 224, top + 224))

x = np.asarray(im, dtype=np.float32) / 255.0
mean = np.array([0.485, 0.456, 0.406], dtype=np.float32)
std = np.array([0.229, 0.224, 0.225], dtype=np.float32)
x = (x - mean) / std
x = np.ascontiguousarray(x.transpose(2, 0, 1)[None])

for _ in range(5):
    session.run(None, {input_name: x})

times = []
for _ in range(30):
    start = time.perf_counter()
    result = session.run(None, {input_name: x})[0]
    times.append(time.perf_counter() - start)

scores = result.reshape(-1)
probs = np.exp(scores - scores.max())
probs = probs / probs.sum()
cls = int(np.argmax(probs))
latency = float(np.mean(times) * 1000)

print("Raw output:", scores)
print("Predicted:", cls, NAMES[cls])
print(f"Confidence: {probs[cls]:.2%}")
print(f"Latency: {latency:.2f} ms")
print(f"FPS (inference-only): {1000/latency:.2f}")
