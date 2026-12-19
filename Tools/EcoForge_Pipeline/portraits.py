"""Layered, supersampled field badges. Coordinates are in 512 px design space."""
import math
from PIL import Image, ImageDraw

from schemas import EcoEntityConfig

S = 3
SIZE = 512 * S
INK = "#102332"
CREAM = "#fff1c6"
GOLD = "#f6c575"


class Badge:
    def __init__(self):
        self.image = Image.new("RGBA", (SIZE, SIZE))
        self.draw = ImageDraw.Draw(self.image)

    @staticmethod
    def coords(values):
        return tuple(round(n * S) for n in values)

    def oval(self, box, color, edge=None, width=3):
        self.draw.ellipse(self.coords(box), fill=color, outline=edge, width=width*S)

    def poly(self, color, *points):
        self.draw.polygon(self.coords(points), fill=color)

    def line(self, color, width, *points):
        self.draw.line(self.coords(points), fill=color, width=width*S, joint="curve")

    def pair(self, fn, color, *points):
        fn(color, *points)
        fn(color, *(512-v if i % 2 == 0 else v for i, v in enumerate(points)))

    def backdrop(self, top, bottom, tint, night):
        self.oval((7, 7, 505, 505), INK)
        self.oval((14, 14, 498, 498), None, tint, 10)
        self.oval((32, 32, 480, 480), None, GOLD, 2)
        for i in range(60):
            a = math.pi*i/30
            def polar(r):
                return (256+r*math.sin(a), 256-r*math.cos(a))
            self.line(CREAM if i % 5 == 0 else tint, 2, *polar(228), *polar(236 if i % 5 == 0 else 231))
        disc = Image.new("L", self.image.size)
        ImageDraw.Draw(disc).ellipse(self.coords((38, 38, 474, 474)), fill=255)
        bg = Image.new("RGB", (1, 2))
        bg.putdata([top, bottom])
        self.image.paste(bg.resize(self.image.size, Image.Resampling.BILINEAR), mask=disc)
        self.oval((184, 77, 328, 221), "#c3e8fd" if night else "#ffe69d")
        if night:
            self.oval((216, 66, 338, 188), "#41437a")
        for x, y, r in [(169,129,5),(335,114,4),(127,182,6),(387,193,6),(106,256,3),
                        (406,254,3),(218,70,3),(313,80,2),(355,159,3),(161,206,2)]:
            self.poly(CREAM, x,y-r*2,x+r*.5,y-1,x+r,y,x+r*.5,y+1,x,y+r*2,x-r*.5,y+1,x-r,y,x-r*.5,y-1)
        self.poly("#334269" if night else "#296260", 41,290,105,228,141,252,211,200,376,268,
                  423,237,470,293,438,369,346,444,161,444,74,370)
        for x,y,h in [(73,324,46),(104,330,84),(140,344,59),(366,350,81),(408,331,47),(437,322,71)]:
            self.poly(INK, x-18,y,x,y-h,x+18,y)
        self.poly(INK, 62,349,152,311,256,342,399,307,450,350,389,423,308,462,199,462,112,412)

    def deer(self):
        for pts in [(207,219,158,178,145,123,158,90),(158,178,108,148,106,115),
                    (160,177,182,147,185,119),(145,128,127,107)]:
            for flip in (False, True):
                p = [512-v if flip and i%2==0 else v for i,v in enumerate(pts)]
                self.line(INK, 16, *p)
                self.line(GOLD, 9, *p)
        self.pair(self.poly, "#69bd83", 153,143,121,139,102,119,136,122)
        self.pair(self.poly, "#bded89", 181,142,199,107,215,102,210,127)
        self.pair(self.poly, INK, 221,237,142,187,77,190,105,245,154,269,208,264)
        self.pair(self.poly, "#d49456", 185,230,135,196,92,198,123,238,164,257)
        self.pair(self.poly, "#773f3d", 179,241,109,209,137,239)
        self.poly("#9d5a36", 206,317,306,317,320,401,360,437,256,464,150,438,192,401)
        self.poly(CREAM, 201,335,310,336,295,407,256,445,217,407)
        self.poly(INK, 154,239,196,186,256,171,316,186,358,239,329,340,292,393,256,408,220,393,183,340)
        self.poly("#d68a49", 163,241,200,193,256,180,312,193,349,241,322,334,284,388,228,388,190,334)
        self.pair(self.poly, "#ffe9b4", 169,251,205,265,238,325,256,347,256,394,222,383,184,320)
        self.pair(self.poly, "#98542c", 163,241,201,193,232,219,188,222)
        self.poly("#28574b", 191,202,216,163,244,175,257,142,282,172,309,164,326,211,278,205,255,228,230,207)
        self.poly("#82bd63", 205,192,222,171,257,199,262,154,278,186,303,175,314,201,274,193,253,216,232,192)
        self.poly(CREAM, 256,228,269,249,256,278,243,249)
        for x in (201,311):
            self.oval((x-14,268,x+14,304), INK)
            self.oval((x-7,272,x+2,281), "white")
            for dx,dy in [(0,0),(-10,9),(10,9)]:
                self.oval((x+dx-3,311+dy,x+dx+3,317+dy), CREAM)
        self.oval((216,322,296,387), CREAM)
        self.poly(INK, 233,337,243,330,269,330,279,337,256,357)
        self.line(INK, 4, 256,351,256,363,268,368)
        self.line(INK, 4, 256,363,244,368)

    def panther(self):
        self.poly("#27284b", 121,424,173,335,338,337,391,424,260,469)
        self.pair(self.poly, "#545287", 255,439,182,357,130,332,164,407)
        for x in (157,355):
            self.oval((x-55,142,x+55,258), INK, "#8984d4", 5)
            self.oval((x-39,160,x+39,237), "#664b79")
        self.poly(INK, 92,273,146,204,220,173,292,173,366,204,420,273,395,342,293,413,219,413,117,342)
        self.poly("#383868", 106,266,151,209,225,181,287,181,361,209,406,266,376,327,256,364,136,327)
        self.pair(self.poly, "#7773ba", 111,263,155,209,227,182,173,223,163,244)
        self.pair(self.poly, "#181f3b", 104,260,191,243,241,268,255,340,203,378,142,358,124,325,88,323,115,295)
        self.pair(self.poly, "#817dd1", 115,301,145,317,183,327,144,331)
        self.pair(self.poly, "#85ffe1", 143,258,191,263,224,282,198,293,171,289)
        self.pair(self.poly, INK, 181,260,194,266,190,292,183,281)
        for x,y,r in [(219,209,7),(201,227,5),(225,236,4),(149,303,4),(172,310,3)]:
            for cx in (x,512-x):
                self.oval((cx-r,y-r,cx+r,y+r), "#212440")
        self.poly("#9997eb", 256,187,270,210,256,249,242,210)
        self.oval((196,333,316,405), "#454473")
        for x in (226,286):
            self.oval((x-37,321,x+37,381), "#646496", INK, 4)
        self.poly(INK, 220,325,239,315,273,315,292,325,256,353)
        self.line("#ad9dd9", 4, 234,324,249,321,274,324)
        for y in (347,359):
            self.pair(self.poly, "#a9a4df", 214,y,111,y+12,203,y+4)

    def observer(self):
        self.poly("#da8844", 97,399,119,367,210,339,306,339,394,367,415,399,336,451,256,471,164,443)
        self.poly("#205355", 170,367,341,367,375,429,256,468,133,427)
        self.poly(INK, 132,225,180,165,341,167,378,211,363,305,385,353,313,395,176,390,127,351,153,293)
        self.oval((150,166,362,368), "#f5ba89", INK, 5)
        self.poly("#ffdaaa", 177,256,209,216,329,221,342,305,310,344,259,364,212,345,173,309)
        self.poly(INK, 141,225,201,181,357,186,370,296,325,257,303,218,278,240,224,252,252,220,204,242,165,289)
        for x in (212,300):
            self.oval((x-11,268,x+11,299), INK)
            self.oval((x-5,271,x+3,279), "white")
            self.oval((x-34,249,x+34,315), None, "#704036", 5)
        self.line("#704036", 5, 244,277,268,277)
        self.line("#9d4941", 5, 236,321,248,328,264,328,276,321)
        self.poly(INK, 79,205,147,160,174,94,249,110,319,87,363,157,433,204,399,230,255,207,111,230)
        self.poly("#d69650", 91,205,154,162,180,103,251,119,314,97,357,163,421,204,393,219,254,198,113,219)
        self.poly("#ffdc85", 91,205,154,162,180,103,201,129,266,143,160,184)
        self.poly("#276161", 148,171,164,145,259,157,347,139,364,168,261,183)
        self.poly(CREAM, 251,142,274,164,251,186,228,164)
        self.poly("#287365", 251,151,261,164,251,178,241,164)
        self.poly("#ff9c42", 169,339,251,369,342,342,322,396,246,424,180,388)
        self.poly("#b64f32", 181,363,253,378,336,355,260,397,237,397)
        self.poly(GOLD, 320,161,327,121,358,98,352,131)

    def finish(self, tint):
        for x,y in [(78,361),(105,397),(140,425),(182,445)]:
            self.pair(self.poly, tint, x,y,x-2,y-38,x+20,y-17,x+19,y+2)
            self.pair(self.poly, "#315959", x,y,x+24,y-1,x+45,y-22,x+21,y-20)
            self.pair(self.poly, CREAM, x+10,y-4,x+2,y-27,x+13,y-8)
        self.poly(INK, 256,412,299,454,256,498,213,454)
        self.line(GOLD, 3, 256,420,290,454,256,489,222,454,256,420)
        self.poly(tint, 256,432,270,454,256,477,242,454)
        self.poly(CREAM, 256,432,256,461,242,454)
        return self.image.resize((512,512), Image.Resampling.LANCZOS)


def render_portrait(row: EcoEntityConfig) -> Image.Image:
    badge = Badge()
    tint = tuple(round(255*max(0, min(1, c))) for c in
                 (row.BodyTintColor.R, row.BodyTintColor.G, row.BodyTintColor.B))
    top, bottom, draw = {
        "Herbivore": ((29,85,86), (155,215,142), badge.deer),
        "Predator": ((31,30,75), (159,130,218), badge.panther),
        "CampNPC": ((50,112,123), (255,200,95), badge.observer),
    }[row.Role]
    badge.backdrop(top, bottom, tint, row.Role == "Predator")
    draw()
    return badge.finish(tint)
