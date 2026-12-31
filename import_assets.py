#!/usr/bin/env python3
"""Builds headers from your own font, cursor and icon files.

Usage: python3 import_assets.py assets
"""
import shutil, sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

# Order: graphics.h enum, then start, volume, calculator
ICONES = ["about", "notepad", "system", "restart", "shutdown", "start", "volume", "calculator", "explorer"]

# Order: graphics.h cursor enum (CURSOR_ARROW .. CURSOR_SIZE_NESW)
CURSORES = [
    ("arrow", ["cursor.cur"]),
    ("size_we", ["size_we.cur", "sizewe.cur"]),
    ("size_ns", ["size_ns.cur", "sizens.cur"]),
    ("size_nwse", ["size_nwse.cur", "sizenwse.cur"]),
    ("size_nesw", ["size_nesw.cur", "sizenesw.cur"]),
]

def tabela(ttf, nome):
    f = ImageFont.truetype(str(ttf), 11, layout_engine=ImageFont.Layout.BASIC) # 8pt at 96 DPI
    if f.getname()[0] != "Tahoma":
        print(f"WARNING: {ttf.name} is '{f.getname()[0]}', not Tahoma")
    linhas = [f"static const glyph_t {nome}[95] = {{"]
    for cod in range(32, 127):
        ch = chr(cod)
        # neighbors pad the drawing area so Pillow does not clip glyph edges
        img = Image.new("1", (96, 13), 0)
        d = ImageDraw.Draw(img)
        d.fontmode = "1" # no antialiasing
        d.text((8, 10), f"H {ch} Hg", font=f, fill=1, anchor="ls")
        pen = 8 + round(f.getlength("H ", mode="1"))
        larg = round(f.getlength(ch, mode="1"))
        pontos = [(x - pen, y) for x in range(pen - 1, pen + larg + 1) for y in range(13)
                  if ch != " " and img.getpixel((x, y))]
        desloca = max([0] + [-x for x, _ in pontos]) # left overhang (v, y...)
        bits = [0] * 13
        for x, y in pontos:
            if x + desloca < 16:
                bits[y] |= 1 << (x + desloca)
        larg = max([larg] + [x + desloca + 1 for x, _ in pontos])
        linhas.append(f"  {{{larg}, {{{', '.join(f'0x{b:03X}' for b in bits)}}}}},")
    return "\n".join(linhas + ["};"])

def icone(caminho, nome):
    img = Image.open(caminho)
    if (16, 16) not in img.info.get("sizes", {img.size}):
        print(f"WARNING: {caminho.name} has no 16x16; will be scaled down")
    else:
        img.size = (16, 16)
    img = img.convert("RGBA")
    if img.size != (16, 16):
        img = img.resize((16, 16), Image.NEAREST)
    px = [f"0x{(r << 16) | (g << 8) | b:06X}" if a >= 128 else "0xFFFFFFFF"
          for r, g, b, a in (img.getpixel((x, y)) for y in range(16) for x in range(16))]
    return f"static const uint32_t ico_{nome}[256] = {{{', '.join(px)}}};"

def ler_cursor(caminho):
    dados = caminho.read_bytes()
    u = lambda o, n=4: int.from_bytes(dados[o:o + n], "little")
    if u(0, 2) != 0 or u(2, 2) != 2:
        sys.exit(f"{caminho.name} is not a .cur file")
    imagens = []
    for i in range(u(4, 2)):
        e = 6 + 16 * i
        off = u(e + 12)
        if u(off) == 40: # plain DIB only
            w, bpp = u(off + 4), u(off + 14, 2)
            imagens.append((-abs(w - 32), bpp, w, u(off + 8) // 2, off, u(e + 4, 2), u(e + 6, 2)))
    if not imagens:
        sys.exit(f"{caminho.name}: unsupported cursor format")
    _, bpp, w, h, off, hx, hy = max(imagens)
    cores = (u(off + 32) or 1 << bpp) if bpp <= 8 else 0
    pal = off + 40
    xor = pal + 4 * cores
    linha, mascara = (w * bpp + 31) // 32 * 4, (w + 31) // 32 * 4
    andm = xor + linha * h
    alfa = bpp == 32 and any(dados[xor + 3:andm:4])
    px = []
    for y in range(h):
        r = h - 1 - y # rows are stored bottom-up
        for x in range(w):
            if bpp >= 24:
                o = xor + r * linha + x * bpp // 8
                cor = u(o, 3)
            else:
                byte = dados[xor + r * linha + x * bpp // 8]
                indice = (byte >> (8 - bpp - x * bpp % 8)) & ((1 << bpp) - 1)
                cor = u(pal + 4 * indice, 3)
            transp = (dados[andm + r * mascara + x // 8] >> (7 - x % 8)) & 1
            if alfa:
                visivel = dados[o + 3] >= 128
            else:
                visivel = not transp or cor != 0
            if transp and cor: # "invert" pixel: draw black
                cor = 0
            px.append(f"0x{cor:06X}" if visivel else "0xFFFFFFFF")
    return w, h, hx, hy, px

def importar_cursores(arq, raiz):
    corpo = [
        "#define WIN2K_CURSORS 1",
        "typedef struct {\n  int w, h, hx, hy;\n  const uint32_t* pixels;\n} win2k_cursor_t;"
    ]
    tabela_cur = []
    achados = []
    for nome, candidatos in CURSORES:
        caminho = next((arq[c] for c in candidatos if c in arq), None)
        if caminho:
            w, h, hx, hy, px = ler_cursor(caminho)
            corpo.append(f"static const uint32_t cur_{nome}[{w * h}] = {{{', '.join(px)}}};")
            tabela_cur.append(f"  {{{w}, {h}, {hx}, {hy}, cur_{nome}}}")
            achados.append(nome)
        else:
            tabela_cur.append("  {0, 0, 0, 0, 0}")
    if achados:
        corpo.append("static const win2k_cursor_t win2k_cursors[5] = {\n" + ",\n".join(tabela_cur) + "\n};")
        (raiz / "win2k_cursor.h").write_text("\n".join(corpo) + "\n")
        print("Imported cursors:", ", ".join(achados))
    faltam = [nome for nome, _ in CURSORES if nome not in achados]
    if faltam:
        print("Using built-in cursors for:", ", ".join(faltam))

def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    pasta, raiz = Path(sys.argv[1]), Path(__file__).parent
    arq = {p.name.lower(): p for p in pasta.iterdir()}

    if "tahoma.ttf" in arq and "tahomabd.ttf" in arq:
        saida = "\n\n".join([
            "#ifndef FONT_H\n#define FONT_H\n\n#include <stdint.h>\n\n#define FONT_HEIGHT 13",
            "typedef struct {\n  uint8_t width;\n  uint16_t rows[13];\n} glyph_t;",
            tabela(arq["tahoma.ttf"], "tahoma_font"),
            tabela(arq["tahomabd.ttf"], "tahoma_bold_font"),
            "#endif\n"])
        if not (raiz / "font.h.bak").exists():
            shutil.copy(raiz / "font.h", raiz / "font.h.bak")
        (raiz / "font.h").write_text(saida)
        print("font.h generated")
    else:
        print("Font not imported: missing tahoma.ttf / tahomabd.ttf")

    importar_cursores(arq, raiz)

    achados = [n for n in ICONES if f"{n}.ico" in arq]
    if achados:
        corpo = [icone(arq[f"{n}.ico"], n) for n in achados]
        ptrs = ", ".join(f"ico_{n}" if n in achados else "0" for n in ICONES)
        corpo.append(f"static const uint32_t* const win2k_icons[9] = {{{ptrs}}};")
        (raiz / "win2k_icons.h").write_text("\n".join(corpo) + "\n")
        print("Imported icons:", ", ".join(achados))
    faltam = [n for n in ICONES if n not in achados]
    if faltam:
        print("Using built-in icons for:", ", ".join(faltam))

if __name__ == "__main__":
    main()
