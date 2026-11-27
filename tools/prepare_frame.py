import json
from pathlib import Path
from textwrap import wrap

from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageOps


def prepare_artwork(path, size):
    with Image.open(path) as source:
        image = source.convert("L").resize(size, Image.Resampling.LANCZOS)
    image = ImageOps.autocontrast(image, cutoff=(0, 0.5))
    image = image.filter(ImageFilter.UnsharpMask(radius=1, percent=120, threshold=3))
    # Lift the shadows to retain fine detail on the one-bit panel.
    return image.point(lambda value: round(255 * (value / 255) ** 0.8))


def prepare_intro(project, site, fonts, size):
    width, height = size
    back = prepare_artwork(site / "src" / "assets" / "ui" / "card-back.webp", size)
    back_frame = back.convert("1", dither=Image.Dither.FLOYDSTEINBERG)

    # Use the label from the site's reveal button.
    prompt = Image.new("1", size, 1)
    label = ImageFont.truetype(str(fonts / "pirata-one-latin-400.woff2"), 39)
    draw = ImageDraw.Draw(prompt)
    draw.text((width // 2, height // 2 - 26), "REVEAL YOUR", font=label, fill=0, anchor="mm")
    draw.text((width // 2, height // 2 + 26), "CARD", font=label, fill=0, anchor="mm")

    frames = (back_frame, prompt)
    (project / "main" / "card_intro.bin").write_bytes(b"".join(frame.tobytes() for frame in frames))
    preview = Image.new("1", (width * len(frames), height), 1)
    for index, frame in enumerate(frames):
        preview.paste(frame, (width * index, 0))
    preview.save(project / "threshold-intro-preview.png")


def main():
    project = Path(__file__).resolve().parents[1]
    site = project / "eink.oracle"
    card_path = site / "content" / "cards" / "the-threshold.json"
    card = json.loads(card_path.read_text(encoding="utf-8"))

    size = (240, 416)
    image = prepare_artwork(project / "THE THRESHOLD.png", size)
    artwork = image.convert("1", dither=Image.Dither.FLOYDSTEINBERG)
    (project / "main" / "threshold.bin").write_bytes(artwork.tobytes())
    artwork.save(project / "threshold-preview.png")

    fonts = site / "src" / "assets" / "fonts"
    prepare_intro(project, site, fonts, size)
    title_font = ImageFont.truetype(str(fonts / "pirata-one-latin-400.woff2"), 29)
    message_font = ImageFont.truetype(str(fonts / "cinzel-latin-400.woff2"), 23)
    caption = Image.new("1", size, 1)
    draw = ImageDraw.Draw(caption)
    center_x = size[0] // 2
    lines = wrap(card["message"], width=17)
    line_height = 32
    first_line_y = (size[1] - (len(lines) - 1) * line_height) // 2 + 12
    draw.text((center_x, first_line_y - 47), card["title"], font=title_font, fill=0, anchor="mm")
    for index, line in enumerate(lines):
        y = first_line_y + index * line_height
        draw.text((center_x, y), line, font=message_font, fill=0, anchor="mm")
    (project / "main" / "threshold_text.bin").write_bytes(caption.tobytes())
    caption.save(project / "threshold-text-preview.png")


if __name__ == "__main__":
    main()
