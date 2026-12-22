"""Generate two original diagnostic backgrounds, disabled until explicitly enabled."""
import pathlib
import struct
import sys
import zlib

def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag+data) & 0xffffffff)

# Large "T5C" bitmap and two contrasting screen colors. No original art is used.
LETTERS = ["11111011111001111","00100010000010000","00100011110010000",
           "00100000001010000","00100000001010000","00100010001010000","00100011110001111"]
def write_png(path, background, accent):
    w,h=960,540
    scale=16
    x0=(w-len(LETTERS[0])*scale)//2
    y0=(h-len(LETTERS)*scale)//2
    rows=[]
    for y in range(h):
        row=bytearray()
        for x in range(w):
            ink=(x0<=x<x0+len(LETTERS[0])*scale and
                 y0<=y<y0+len(LETTERS)*scale and LETTERS[(y-y0)//scale][(x-x0)//scale]=="1")
            bars=(y<54 or y>=h-54)
            row.extend((245,238,218) if ink else accent if bars else background)
        rows.append(b"\0"+row)
    data=b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,2,0,0,0))
    data+=chunk(b"IDAT",zlib.compress(b"".join(rows),9))+chunk(b"IEND",b"")
    path.write_bytes(data)

root=pathlib.Path(sys.argv[1])
folder=root/"mods"/"t5c-test"/"screens"
folder.mkdir(parents=True,exist_ok=True)
write_png(folder/"startup.png",(21,47,80),(63,124,201))
write_png(folder/"world.png",(70,31,16),(193,101,39))
(root/"mods"/"enabled.example.txt").write_text("# Copy to enabled.txt to activate the optional test pack.\nt5c-test\n", encoding="utf-8")

# Separate original diagnostic cursor, not part of the existing screen pack.
# A 4x supersampled polygon with translucent edge and interior tests straight
# alpha. The logical mouse point is its upper-left tip at (0,0).
def inside(poly, x, y):
    hit=False
    for i,(ax,ay) in enumerate(poly):
        bx,by=poly[i-1]
        if (ay>y)!=(by>y) and x < (bx-ax)*(y-ay)/(by-ay)+ax:
            hit=not hit
    return hit

def write_cursor(path):
    w,h=32,38
    outline=[(0,0),(4,33),(12,23),(19,37),(25,33),(18,20),(31,18)]
    fill=[(3,5),(6,26),(12,19),(20,34),(22,32),(15,18),(26,16)]
    rows=[]
    for y in range(h):
        row=bytearray()
        for x in range(w):
            total=0
            rgb=[0,0,0]
            for sy in range(4):
                for sx in range(4):
                    px=x+(sx+.5)/4
                    py=y+(sy+.5)/4
                    if inside(fill,px,py):
                        color=(82,245,209,215)
                    elif inside(outline,px,py):
                        color=(11,36,46,255)
                    else:
                        continue
                    a=color[3]
                    total+=a
                    for i in range(3):
                        rgb[i]+=color[i]*a
            row.extend([round(c/total) if total else 0 for c in rgb]+[round(total/16)])
        rows.append(b"\0"+row)
    data=b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,6,0,0,0))
    data+=chunk(b"IDAT",zlib.compress(b"".join(rows),9))+chunk(b"IEND",b"")
    path.write_bytes(data)

cursor_folder=root/"mods"/"t5c-cursor-test"/"sprites"
cursor_folder.mkdir(parents=True,exist_ok=True)
write_cursor(cursor_folder/"cursor.png")
(root/"mods"/"enabled-cursor.example.txt").write_text(
    "# Append the ID below to enabled.txt to test the original native RGBA cursor.\n"
    "t5c-cursor-test\n",encoding="utf-8")
