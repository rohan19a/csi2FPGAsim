"""Draws the csi2sim architecture diagram (DESIGN §2).

    python3 docs/architecture.py

writes docs/architecture.svg and, if rsvg-convert is installed, docs/architecture.png.
The layout is an explicit grid: every box and arrow below has fixed coordinates, so
moving a box means moving its arrows too. Arrows follow the #include graph.
"""
import pathlib
import shutil
import subprocess
from xml.sax.saxutils import escape

W, H = 1830, 1085
SANS = "Helvetica Neue, Helvetica, Arial, sans-serif"
MONO = "Menlo, SF Mono, Consolas, monospace"
INK, SUB, ARROW = "#1A202C", "#4A5568", "#718096"

C = {
    "exe": ("#4A5568", "#F7FAFC", "#A0AEC0"),   # node stroke, cluster fill, cluster stroke
    "viewer": ("#6B46C1", "#F5F0FF", "#6B46C1"),
    "sim": ("#2C7A7B", "#EEFBF8", "#2C7A7B"),
    "core": ("#2B6CB0", "#EEF5FD", "#2B6CB0"),
    "ext": ("#C05621", "#FFFAF0", "#C05621"),
}

out = []


def text(x, y, s, size=12, weight="normal", fill=INK, family=SANS, anchor="start"):
    out.append(
        f'<text x="{x}" y="{y}" font-family="{family}" font-size="{size}" '
        f'font-weight="{weight}" fill="{fill}" text-anchor="{anchor}">{escape(s)}</text>'
    )


def cluster(x, y, w, h, title, sub, kind, dashed=False, label_at="top", fill=None):
    _, cfill, cstroke = C[kind]
    dash = ' stroke-dasharray="6 4"' if dashed else ""
    out.append(
        f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="12" fill="{fill or cfill}" '
        f'stroke="{cstroke}" stroke-width="1.4"{dash}/>'
    )
    ly = y + 22 if label_at == "top" else y + h - 11
    if title:
        text(x + 14, ly, title, size=15, weight="bold", family=MONO)
        tx = x + 14 + len(title) * 9.1 + 10
    else:
        tx = x + 14
    if sub:
        text(tx, ly, sub, size=12, fill=cstroke)


def box(x, y, w, h, title, lines=(), kind="core", dashed=False, tag=None):
    stroke = C[kind][0]
    fill = C["ext"][1] if kind == "ext" else "white"
    dash = ' stroke-dasharray="6 3.5"' if dashed else ""
    out.append(
        f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="9" fill="{fill}" '
        f'stroke="{stroke}" stroke-width="1.6"{dash}/>'
    )
    cx = x + w / 2
    n = len(lines)
    ty = y + h / 2 - (n * 15) / 2 + 5
    if tag:
        tw = len(title) * 8.0
        text(cx - (tw + 8 + len(tag) * 6.3) / 2, ty, title, size=13.5, weight="bold", family=MONO)
        text(cx - (tw + 8 + len(tag) * 6.3) / 2 + tw + 8, ty, tag, size=11, fill=stroke)
    else:
        text(cx, ty, title, size=13.5, weight="bold", family=MONO, anchor="middle")
    for i, line in enumerate(lines):
        text(cx, ty + 17 + i * 15, line, size=11.5, fill=SUB, anchor="middle")


def arrow(points, dashed=False, label=None, label_at=None, label_anchor="start"):
    """Orthogonal polyline with rounded corners and an arrowhead at the end."""
    r = 9
    d = f"M {points[0][0]} {points[0][1]}"
    for i in range(1, len(points) - 1):
        (x0, y0), (x1, y1), (x2, y2) = points[i - 1], points[i], points[i + 1]

        def toward(ax, ay, bx, by, dist):
            dx, dy = bx - ax, by - ay
            length = max(abs(dx), abs(dy)) or 1
            return ax + dx / length * dist, ay + dy / length * dist

        a = toward(x1, y1, x0, y0, r)
        b = toward(x1, y1, x2, y2, r)
        d += f" L {a[0]} {a[1]} Q {x1} {y1} {b[0]} {b[1]}"
    d += f" L {points[-1][0]} {points[-1][1]}"
    dash = ' stroke-dasharray="6 4"' if dashed else ""
    out.append(
        f'<path d="{d}" fill="none" stroke="{ARROW}" stroke-width="1.6"{dash} '
        f'marker-end="url(#head)"/>'
    )
    if label:
        lx, ly = label_at
        text(lx, ly, label, size=11, fill=ARROW, anchor=label_anchor)


# ---- header and legend -------------------------------------------------------
text(30, 48, "csi2sim architecture", size=26, weight="bold")
text(30, 74, "CMake targets and the modules inside them. Arrows point from a user to what it uses.",
     size=13, fill=SUB)
lx = 30
ly = 92
out.append(f'<rect x="{lx}" y="{ly}" width="34" height="18" rx="5" fill="white" stroke="{SUB}" stroke-width="1.4"/>')
text(lx + 42, ly + 13.5, "compiled", size=12, fill=SUB)
lx += 120
out.append(f'<rect x="{lx}" y="{ly}" width="34" height="18" rx="5" fill="white" stroke="{SUB}" stroke-width="1.4" stroke-dasharray="5 3"/>')
text(lx + 42, ly + 13.5, "header-only", size=12, fill=SUB)
lx += 135
out.append(f'<rect x="{lx}" y="{ly}" width="34" height="18" rx="5" fill="{C["ext"][1]}" stroke="{C["ext"][0]}" stroke-width="1.4"/>')
text(lx + 42, ly + 13.5, "outside csi2sim", size=12, fill=SUB)
lx += 150
out.append(f'<path d="M {lx} {ly + 9} L {lx + 34} {ly + 9}" stroke="{ARROW}" stroke-width="1.6" marker-end="url(#head)"/>')
text(lx + 42, ly + 13.5, "uses", size=12, fill=SUB)

# ---- executables ----------------------------------------------------------------
cluster(250, 128, 1560, 106, "Executables", "build/bin/", "exe")
EY, EH = 162, 58
box(265, EY, 230, EH, "csi2sim_viewer_tests", ["unit tests: viewer_model"], "exe")
box(525, EY, 260, EH, "view_axis_invert", ["live GUI · examples/axis_invert"], "exe")
box(835, EY, 230, EH, "csi2sim", ["command-line tool · apps/cli"], "exe")
box(1095, EY, 230, EH, "tb_axis_invert", ["doctest · examples/axis_invert"], "exe")
box(1345, EY, 240, EH, "tb_ppi_loopback_l{1,2,4}", ["doctest · examples/ppi_loopback"], "exe")
box(1605, EY, 190, EH, "csi2sim_core_tests", ["unit tests: core"], "exe")

# ---- libs/viewer --------------------------------------------------------------------
cluster(260, 270, 650, 305, "libs/viewer", "csi2sim::viewer", "viewer")
box(280, 312, 290, 72, "viewer.cpp", ["run() · run_cli() · SDL window + ImGui", "worker thread drives a Pipeline"],
    "viewer", tag="csi2sim::viewer")
box(600, 312, 290, 72, "video_pipeline.hpp", ["VideoPipeline<Traits>: the camera", "chain around one Verilated DUT"],
    "viewer", dashed=True)
cluster(280, 414, 610, 146, None, "csi2sim::viewer_model  ·  no SDL, no Verilator", "viewer",
        dashed=True, label_at="bottom", fill="#FBF9FF")
box(296, 428, 210, 72, "pipeline", ["Pipeline · PipelineConfig", "inspect_packet · run_headless"], "viewer")
box(546, 428, 170, 72, "board", ["Board: snapshot exchange", "GUI <-> sim thread"], "viewer")
box(736, 428, 138, 72, "image", ["LivePainter", "to_rgba()"], "viewer")

# ---- libs/sim -----------------------------------------------------------------------
cluster(990, 270, 530, 305, "libs/sim", "header-only", "sim")
box(1010, 312, 240, 72, "sim/axis_video", ["AxisVideoSource", "AxisVideoSink"], "sim", dashed=True)
box(1270, 312, 230, 72, "sim/ppi", ["PpiSource", "PpiSink"], "sim", dashed=True)
box(1060, 456, 390, 82, "sim/sim · sim/ports",
    ["Sim<Dut>: clock · eval · reset · FST trace", "Component: drive() / sample() · port bundles"],
    "sim", dashed=True)

# ---- outside: left and right columns -----------------------------------------------
box(30, 300, 190, 50, "SDL3", ["system package"], "ext")
box(30, 364, 190, 50, "Dear ImGui", ["third_party/imgui"], "ext")
box(1560, 312, 250, 72, "your RTL", ["examples/*/rtl/*.sv"], "ext")
box(1560, 456, 250, 82, "Verilator", ["verilated.h · V<TOP> model,", "built by csi2sim_add_testbench()"], "ext")
box(20, 920, 160, 64, "ffmpeg", ["+ ffprobe, spawned", "at run time"], "ext")

# ---- libs/core ----------------------------------------------------------------------
cluster(260, 642, 1260, 420, "libs/core", "static library · csi2sim::core · no Verilator, no GUI", "core")
box(300, 688, 340, 66, "video/axis_video", ["BeatGenerator · FrameAssembler (UG934 packing)"], "core")
box(915, 688, 360, 66, "phy/ppi", ["PpiTransmitter · PpiReceiver (D-PHY PPI lanes)"], "core")
box(300, 804, 340, 66, "io/frame_io", ["FrameSource · FrameSink", "Pattern · Memory · RawFile · Ffmpeg"], "core")
box(710, 804, 360, 66, "csi2/encoder", ["Encoder · fault injection"], "core")
box(1120, 804, 360, 66, "csi2/decoder", ["Decoder · DecoderStats (reference RX)"], "core")
box(300, 920, 340, 64, "detail/subprocess", ["posix_spawn + pipe (private)"], "core")
box(710, 920, 770, 64, "csi2/packet · csi2/payload",
    ["header · ECC · CRC-16 · pack / unpack lines (RAW8/10/12, RGB888, YUV422)"], "core")
out.append(f'<rect x="300" y="1004" width="1180" height="40" rx="9" fill="white" stroke="{C["core"][0]}" stroke-width="1.6"/>')
text(318, 1029, "frame · rng · error", size=13.5, weight="bold", family=MONO)
text(500, 1029, "PixelFormat · FrameFormat · Frame · Rng · Error  —  shared by every core module",
     size=11.5, fill=SUB)

# ---- arrows -------------------------------------------------------------------------------
# executables
arrow([(600, EY + EH), (600, 254), (545, 254), (545, 312)])            # view -> viewer.cpp
arrow([(700, EY + EH), (700, 312)])                                    # view -> video_pipeline
arrow([(950, EY + EH), (950, 642)])                                    # cli -> core
arrow([(1210, EY + EH), (1210, 312)])                                  # tb_axis -> sim/axis_video
arrow([(1465, EY + EH), (1465, 312)])                                  # tb_ppi -> sim/ppi
# viewer
arrow([(280, 330), (220, 330), (220, 325)][:2])                        # viewer.cpp -> SDL3
arrow([(280, 368), (250, 368), (250, 389), (220, 389)])                # viewer.cpp -> ImGui
arrow([(520, 384), (520, 414)])                                        # viewer.cpp -> model
arrow([(760, 384), (760, 414)])                                        # video_pipeline -> model
arrow([(890, 348), (1010, 348)])                                       # video_pipeline -> sim/axis_video
arrow([(506, 464), (546, 464)])                                        # pipeline -> board
arrow([(720, 560), (720, 642)])                                        # model -> core
# sim
arrow([(1130, 384), (1130, 456)])                                      # sim/axis_video -> sim/sim
arrow([(1385, 384), (1385, 456)])                                      # sim/ppi -> sim/sim
arrow([(1450, 497), (1560, 497)])                                      # sim/sim -> Verilator
arrow([(1685, 384), (1685, 456)], dashed=True, label="verilated into",
      label_at=(1695, 424))                                            # RTL -> Verilator
arrow([(1255, 538), (1255, 642)], label="AxisVideo* wrap video/ · Ppi* wrap phy/",
      label_at=(1265, 614))                                            # sim -> core
# core
arrow([(470, 754), (470, 804)])                                        # video -> io
arrow([(935, 754), (935, 779), (600, 779), (600, 804)])                # phy -> io
arrow([(1000, 754), (1000, 804)])                                      # phy -> encoder
arrow([(1240, 754), (1240, 804)])                                      # phy -> decoder
arrow([(470, 870), (470, 920)])                                        # io -> subprocess
arrow([(890, 870), (890, 920)])                                        # encoder -> packet/payload
arrow([(1300, 870), (1300, 920)])                                      # decoder -> packet/payload
arrow([(300, 952), (180, 952)], dashed=True, label="spawns",
      label_at=(220, 944), label_anchor="middle")                      # subprocess -> ffmpeg

svg = f'''<?xml version="1.0" encoding="UTF-8"?>
<!-- csi2sim architecture (DESIGN §2). Generated by docs/architecture.py: edit that
     and re-run it instead of editing this file. -->
<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">
<defs>
  <marker id="head" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="8" markerHeight="8"
          orient="auto-start-reverse" markerUnits="userSpaceOnUse">
    <path d="M 0 0 L 10 5 L 0 10 z" fill="{ARROW}"/>
  </marker>
</defs>
<rect width="100%" height="100%" fill="white"/>
''' + "\n".join(out) + "\n</svg>\n"
here = pathlib.Path(__file__).resolve().parent
svg_path = here / "architecture.svg"
svg_path.write_text(svg)
print(f"wrote {svg_path}")
if shutil.which("rsvg-convert"):
    png_path = here / "architecture.png"
    subprocess.run(["rsvg-convert", "-z", "2", str(svg_path), "-o", str(png_path)], check=True)
    print(f"wrote {png_path}")
else:
    print("rsvg-convert not found (brew install librsvg): PNG not updated")
