"""Render both checked-in symbol formats. Requires Pillow and fontTools."""
import io
import re
import unittest
from pathlib import Path

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1] / 'common/include/nxrpg'


class SymbolTest(unittest.TestCase):
    def test_same_pixels(self):
        source = (ROOT / 'glyph_ttf.hpp').read_text(encoding='ascii')
        data = bytes(map(int, re.findall(r'\d+', source.split('= {')[1])))
        font = ImageFont.truetype(io.BytesIO(data), 12)
        cmap = TTFont(io.BytesIO(data)).getBestCmap()
        rows = (ROOT / 'glyph_rows.hpp').read_text(encoding='ascii')
        glyphs = {int(cp, 16): list(map(int, bits.split(','))) for cp, bits in
                  re.findall(r'\{0x(....), true, \{(.*?)\}\}', rows)}
        self.assertEqual(set(glyphs), set(cmap))
        self.assertNotEqual(glyphs[0x2714], glyphs[0x2713])
        for cp in [ord('A'), ord('中'), 0x3000, 0xfffd, 0x10fffd]:
            self.assertNotIn(cp, cmap)
        for cp, bits in glyphs.items():
            with self.subTest(codepoint=hex(cp)):
                image = Image.new('L', (12, 12))
                ImageDraw.Draw(image).text((0, 10), chr(cp), font=font, anchor='ls', fill=255)
                self.assertIsNotNone(image.getbbox())
                self.assertEqual(bits, [sum((image.getpixel((x, y)) > 127) << x for x in range(12))
                                        for y in range(12)])


if __name__ == '__main__':
    unittest.main()
