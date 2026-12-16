# The 007 Remastered launcher's icon (launcher/icon.ico, icon.png, icon-512.png), drawn here: black and fire orange,
# a gun barrel's rifling, 007 in Lato Black Italic. Needs pycairo and Pillow, and the Lato fonts.
#   python3 launcher/icon-source/make_icon.py launcher
import cairo, math, sys
def draw(S, small=False):
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, S, S); c = cairo.Context(surf)
    u = S / 512.0; c.scale(u, u)
    # the tile: a rounded square, near-black with a warm glow from the middle
    r, m = 112, 16
    def rr(x, y, w, h, r):
        c.new_sub_path(); c.arc(x+w-r, y+r, r, -math.pi/2, 0); c.arc(x+w-r, y+h-r, r, 0, math.pi/2)
        c.arc(x+r, y+h-r, r, math.pi/2, math.pi); c.arc(x+r, y+r, r, math.pi, 1.5*math.pi); c.close_path()
    rr(m, m, 512-2*m, 512-2*m, r)
    g = cairo.RadialGradient(256, 236, 10, 256, 256, 300)
    g.add_color_stop_rgb(0, 0.20, 0.12, 0.06); g.add_color_stop_rgb(0.55, 0.07, 0.05, 0.04); g.add_color_stop_rgb(1, 0.02, 0.02, 0.025)
    c.set_source(g); c.fill_preserve()
    c.save(); c.clip()
    # a gun barrel's rifling: rings and curved grooves, faint
    if not small:
        # the barrel: darker toward its middle, and its rifling as eight spiral grooves
        bg = cairo.RadialGradient(256, 256, 30, 256, 256, 210)
        bg.add_color_stop_rgba(0, 0, 0, 0, 0.0); bg.add_color_stop_rgba(0.7, 0, 0, 0, 0.0); bg.add_color_stop_rgba(1, 0, 0, 0, 0.35)
        c.arc(256, 256, 210, 0, 2*math.pi); c.set_source(bg); c.fill()
        for i in range(8):
            c.save(); c.translate(256, 256); c.rotate(i * math.pi / 4)
            steps = 40
            for j in range(steps + 1):
                t = j / steps; rad = 40 + 165 * t; ang = 0.9 * t
                px, py = rad * math.cos(ang), rad * math.sin(ang)
                (c.move_to if j == 0 else c.line_to)(px, py)
            c.set_line_width(9); c.set_line_cap(cairo.LINE_CAP_ROUND)
            c.set_source_rgba(0.95, 0.55, 0.15, 0.09); c.stroke(); c.restore()
        c.arc(256, 256, 186, 0, 2*math.pi); c.set_line_width(4); c.set_source_rgba(0.95, 0.6, 0.2, 0.18); c.stroke()
    c.restore()
    # the bright ring
    c.arc(256, 256, 214, 0, 2*math.pi); c.set_line_width(14 if not small else 22)
    gr = cairo.LinearGradient(0, 40, 0, 470)
    gr.add_color_stop_rgb(0, 1.0, 0.86, 0.50); gr.add_color_stop_rgb(1, 0.85, 0.42, 0.08)
    c.set_source(gr); c.stroke()
    # 007: heavy italic, gold to fire orange, a dark shadow under it
    c.select_font_face('Lato Black', cairo.FONT_SLANT_ITALIC, cairo.FONT_WEIGHT_BOLD)
    fs = 178 if not small else 236
    c.set_font_size(fs)
    t = '007'; xb, yb, w, h, xa, ya = c.text_extents(t)
    x = 256 - w/2 - xb - 4; y = (236 if not small else 262) - (h/2 + yb)
    c.move_to(x + 6, y + 8); c.text_path(t); c.set_source_rgba(0, 0, 0, 0.55); c.fill()
    c.move_to(x, y); c.text_path(t)
    tg = cairo.LinearGradient(0, y + yb, 0, y + yb + h)
    tg.add_color_stop_rgb(0, 1.0, 0.93, 0.70); tg.add_color_stop_rgb(0.5, 0.99, 0.74, 0.30); tg.add_color_stop_rgb(1, 0.93, 0.45, 0.10)
    c.set_source(tg); c.fill_preserve()
    c.set_line_width(3); c.set_source_rgba(0.25, 0.10, 0.02, 0.8); c.stroke()
    if not small:
        c.select_font_face('Lato Heavy', cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
        c.set_font_size(33); t2 = 'REMASTERED'
        xb, yb, w, h, xa, ya = c.text_extents(t2)
        # letter-spaced
        sp = 7; total = w + sp*(len(t2)-1); cx = 256 - total/2
        for ch in t2:
            e = c.text_extents(ch); c.move_to(cx, 352); c.text_path(ch); cx += e.x_advance + sp
        c.set_source_rgb(0.93, 0.84, 0.68); c.fill()
    return surf
if __name__ == '__main__':
    out = sys.argv[1]
    from PIL import Image
    import io
    def pil(S, small):
        buf = io.BytesIO(); draw(S, small).write_to_png(buf); buf.seek(0); return Image.open(buf).convert('RGBA')
    big = pil(512, False); big.save(out + '/icon-512.png'); pil(256, False).save(out + '/icon.png')
    sizes = {s: pil(s, s <= 64) for s in (16, 24, 32, 48, 64, 128, 256)}
    sizes[256].save(out + '/icon.ico', sizes=[(s, s) for s in sizes], append_images=[sizes[s] for s in (16, 24, 32, 48, 64, 128)])
    sheet = Image.new('RGBA', (512 + 256 + 64 + 48 + 32 + 16 + 120, 512), (60, 60, 60, 255)); x = 0
    for im in [big, sizes[256], sizes[64], sizes[48], sizes[32], sizes[16]]:
        sheet.paste(im, (x, 0), im); x += im.size[0] + 20
    sheet.save(out + '/preview.png')
