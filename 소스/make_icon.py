"""LandNoteZip 아이콘. python make_icon.py -> src/app.ico"""
from pathlib import Path
from PIL import Image, ImageDraw
S = 1024
img = Image.new("RGBA", (S, S), (0, 0, 0, 0)); grad = Image.new("RGBA", (S, S)); g = ImageDraw.Draw(grad)
a, b = (255, 196, 60), (232, 140, 20)
for y in range(S):
    t = y / (S - 1); g.line([(0, y), (S, y)], fill=tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3)) + (255,))
mask = Image.new("L", (S, S), 0); ImageDraw.Draw(mask).rounded_rectangle([40, 40, S - 40, S - 40], radius=200, fill=255)
img.paste(grad, (0, 0), mask); d = ImageDraw.Draw(img)
W, N = (255, 255, 255, 255), (40, 52, 84, 255)
d.rounded_rectangle([190, 230, 834, 824], 60, fill=W)                       # 상자
d.rectangle([190, 380, 834, 412], fill=(225, 230, 240, 255))
for i in range(6):                                                          # 지퍼
    y = 230 + i * 58; x = 452 if i % 2 == 0 else 512
    d.rectangle([x, y, x + 60, y + 36], fill=N)
d.rounded_rectangle([442, 590, 582, 760], 36, fill=N); d.rounded_rectangle([484, 660, 540, 722], 20, fill=W)
img.save(Path(__file__).parent / "src" / "app.ico", sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
img.resize((256, 256), Image.LANCZOS).save(Path(__file__).parent / "src" / "icon_preview.png")
