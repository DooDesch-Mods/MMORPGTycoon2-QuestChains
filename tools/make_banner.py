"""Draw assets/brand/banner.png from a 1920x1080 game capture. Usage: python tools/make_banner.py CAPTURE.png (needs Pillow, Windows fonts)"""
import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT, SCALE = 1920, 640, 2
NIGHT, INK, MUTED, CYAN, GOLD = (11, 23, 34), (242, 247, 252), (168, 196, 212), (99, 230, 213), (255, 200, 97)


def font(name, size): return ImageFont.truetype(f"C:/Windows/Fonts/{name}.ttf", size * SCALE)


def card(draw, x, y, number, quest, giver, accent):
    s, w, h = SCALE, 330, 96
    draw.rounded_rectangle([x * s, y * s, (x + w) * s, (y + h) * s], 14 * s, fill=(16, 36, 50, 240), outline=accent, width=2 * s)
    draw.ellipse([(x + 18) * s, (y + 26) * s, (x + 62) * s, (y + 70) * s], fill=accent)
    draw.text(((x + 40) * s, (y + 47) * s), number, font=font("seguisb", 25), fill=NIGHT, anchor="mm")
    draw.text(((x + 80) * s, (y + 18) * s), quest, font=font("seguisb", 23), fill=INK)
    draw.text(((x + 80) * s, (y + 51) * s), giver, font=font("segoeui", 18), fill=MUTED)


def link(draw, x, y):
    s = SCALE
    for offset in (0, 26):
        draw.rounded_rectangle([(x + offset) * s, (y - 11) * s, (x + offset + 42) * s, (y + 11) * s], 11 * s, outline=GOLD, width=5 * s)


def main():
    # The strip between the game's upper panels and its toolbar shows the scene alone.
    scene = Image.open(sys.argv[1]).convert("RGB").crop((0, 318, WIDTH, 318 + HEIGHT)).resize((WIDTH * SCALE, HEIGHT * SCALE), Image.LANCZOS)
    fade = Image.new("L", (WIDTH, 1))
    for x in range(WIDTH): fade.putpixel((x, 0), int(255 * max(0.0, min(0.96, (1010 - x) / 130))))
    banner = Image.composite(Image.new("RGB", scene.size, NIGHT), scene, fade.resize(scene.size))
    layer = Image.new("RGBA", banner.size)
    draw, s = ImageDraw.Draw(layer), SCALE
    draw.text((76 * s, 62 * s), "A MOD FOR MMORPG TYCOON 2", font=font("segoeui", 24), fill=MUTED)
    draw.text((72 * s, 96 * s), "QUEST", font=font("segoeuib", 104), fill=INK)
    draw.text((426 * s, 96 * s), "CHAINS", font=font("segoeuib", 104), fill=CYAN)
    draw.rectangle([78 * s, 246 * s, 154 * s, 251 * s], fill=GOLD)
    draw.text((76 * s, 274 * s), "You decide which quest comes first.", font=font("seguisb", 36), fill=INK)
    draw.text((76 * s, 328 * s), "Across quest givers and regions. Level-ups no longer delete quests.", font=font("segoeui", 24), fill=MUTED)
    card(draw, 76, 412, "1", "Find my watch", "Axxura the Wise", GOLD)
    link(draw, 422, 460)
    card(draw, 506, 412, "2", "Search for the letter", "Braqq the Strong", CYAN)
    draw.text((76 * s, 560 * s), "Powered by MT2 Mod Framework", font=font("segoeui", 20), fill=MUTED)
    banner.paste(layer, (0, 0), layer)
    target = ROOT / "assets/brand/banner.png"
    target.parent.mkdir(parents=True, exist_ok=True)
    banner.resize((WIDTH, HEIGHT), Image.LANCZOS).save(target, optimize=True)
    print(target)


if __name__ == "__main__":
    main()
