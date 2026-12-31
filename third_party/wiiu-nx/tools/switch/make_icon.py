"""WiiU-nx's own icon: two stacked screens becoming one wide screen, on the window's teal. make_icon.py <png> <ico>"""
import sys
from PIL import Image, ImageDraw
N, K = 1024, 4
S = N * K
def u(v): return int(round(v * K))
# the plate: a rounded square with a top-left to bottom-right teal gradient
grad = Image.new('RGB', (S, S))
px = grad.load()
a, b = (0x0f, 0x8f, 0x7e), (0x00, 0x4f, 0x47)
line = Image.new('RGB', (2 * S, 1))
for x in range(2 * S):
    t = x / (2 * S - 1)
    line.putpixel((x, 0), tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3)))
for y in range(S):
    grad.paste(line.crop((y, 0, y + S, 1)), (0, y))
mask = Image.new('L', (S, S), 0)
ImageDraw.Draw(mask).rounded_rectangle((u(40), u(40), u(N - 40), u(N - 40)), radius=u(215), fill=255)
icon = Image.new('RGBA', (S, S), (0, 0, 0, 0))
icon.paste(grad, (0, 0), mask)
d = ImageDraw.Draw(icon)
white, soft, mint = (255, 255, 255, 255), (255, 255, 255, 215), (0x9d, 0xf2, 0xdf, 255)
# left: the two stacked screens (the top one wider)
d.rounded_rectangle((u(130), u(345), u(400), u(505)), radius=u(28), fill=white)
d.rounded_rectangle((u(163), u(535), u(367), u(685)), radius=u(28), fill=soft)
# the arrow
d.rounded_rectangle((u(432), u(492), u(500), u(538)), radius=u(23), fill=mint)
d.polygon([(u(485), u(450)), (u(555), u(515)), (u(485), u(580))], fill=mint)
# right: one wide screen, a frame with both pictures side by side inside
d.rounded_rectangle((u(590), u(385), u(900), u(645)), radius=u(40), fill=white)
d.rounded_rectangle((u(614), u(409), u(876), u(621)), radius=u(20), fill=(0x00, 0x5a, 0x50, 255))
d.rounded_rectangle((u(634), u(455), u(774), u(575)), radius=u(12), fill=mint)
d.rounded_rectangle((u(790), u(480), u(856), u(550)), radius=u(10), fill=(0x9d, 0xf2, 0xdf, 150))
icon = icon.resize((N, N), Image.LANCZOS)
icon.save(sys.argv[1])
icon.save(sys.argv[2], sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
icon.resize((256, 256), Image.LANCZOS).save(sys.argv[1].replace('.png', '-256.png'))
icon.resize((48, 48), Image.LANCZOS).save(sys.argv[1].replace('.png', '-48.png'))
