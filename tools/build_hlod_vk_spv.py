import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DXC = os.environ.get("DXC") or shutil.which("dxc") or r"E:\Tools\dxc\bin\x64\dxc.exe"
GLSLANG = os.environ.get("GLSLANG_VALIDATOR") or shutil.which("glslangValidator") or r"E:\Tools\RenderDoc\RenderDoc_1.45_64\plugins\spirv\glslangValidator.exe"
SPV_HDR = os.path.join(ROOT, "tools", "spv_header.py")
OUT_DIR = os.path.join(ROOT, "src", "features", "far-lod")
TRASH = tempfile.gettempdir()

def run(cmd):
    print("RUN:", " ".join(cmd), flush=True)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.stdout:
        print(r.stdout.strip())
    if r.stderr:
        print(r.stderr.strip(), file=sys.stderr)
    if r.returncode != 0:
        raise RuntimeError(f"Command failed (rc={r.returncode}): {cmd[0]}")

def extract_array(text, name):
    m = re.search(rf"{re.escape(name)}\s*\[[^\]]*\]\s*=\s*\{{([^}}]+)\}}", text, re.S)
    if not m:
        raise RuntimeError(f"Array {name} not found")
    return [int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\d+", m.group(1))]

def build_bc7_spv():
    bptc_c = open(os.path.join(ROOT, "lib", "libfo76utils", "src", "bptc-tables.c"), "r", encoding="utf-8").read()
    p2 = extract_array(bptc_c, "detex_bptc_table_P2")
    anc = extract_array(bptc_c, "detex_bptc_table_anchor_index_second_subset")
    assert len(p2) == 64 * 16, f"Expected 1024 P2 entries, got {len(p2)}"
    assert len(anc) == 64, f"Expected 64 ANCHOR2 entries, got {len(anc)}"
    p2_masks = []
    for pt in range(64):
        bits = 0
        for i in range(16):
            if p2[pt * 16 + i]:
                bits |= (1 << i)
        p2_masks.append(f"{bits}u")
    tables = (
        "const uint P2SUB[64] = uint[64](" + ",".join(p2_masks) + ");\n"
        "const int ANCHOR2[64] = int[64](" + ",".join(str(x) for x in anc) + ");\n"
    )

    glsl = open(os.path.join(ROOT, "res", "shaders", "features", "far-lod", "lodgen_bc7.glsl"), "r", encoding="utf-8").read()
    glsl = glsl.replace("#version 430 core", "#version 450")
    glsl = glsl.replace("layout( std430, binding = 0 )", "layout( std430, set = 0, binding = 0 )")
    glsl = glsl.replace("layout( std430, binding = 1 )", "layout( std430, set = 0, binding = 1 )")
    glsl = glsl.replace("layout( std430, binding = 2 )", "layout( std430, set = 0, binding = 2 )")
    glsl = glsl.replace("layout( std430, binding = 3 )", "layout( std430, set = 0, binding = 3 )")

    old_unif = (
        "uniform int uPass;\n"
        "uniform int uW;\n"
        "uniform int uH;\n"
        "uniform int uBw;\n"
        "uniform int uFirst;\n"
        "uniform int uCount;\n"
        "uniform ivec4 uWt;"
    )
    new_pc = (
        "layout( push_constant ) uniform PC {\n"
        "\tint uPass;\n"
        "\tint uW;\n"
        "\tint uH;\n"
        "\tint uBw;\n"
        "\tint uFirst;\n"
        "\tint uCount;\n"
        "\tint _pad0;\n"
        "\tint _pad1;\n"
        "\tivec4 uWt;\n"
        "};"
    )
    assert old_unif in glsl, "Uniform block not found in lodgen_bc7.glsl"
    glsl = glsl.replace(old_unif, new_pc)
    assert "%TABLES%" in glsl, "%TABLES% placeholder not found"
    glsl = glsl.replace("%TABLES%", tables)

    # Wave 149A-fix: unroll pass-2 phase loop so mode (7/3/1) is compile-time constant
    # when glslangValidator -Os inlines mode2sub(), and mark key float terms `precise`
    # (SPIR-V NoContraction) so FMA contraction matches OpenGL 4.3 / CPU LodgenBc7.
    old_p2 = (
        "\tfor ( int ph = 0; ph < 3; ph++ ) {\n"
        "\t\tif ( ph > 0 && !opaque )\n"
        "\t\t\tbreak;\n"
        "\t\tif ( bestErr <= 0 )\n"
        "\t\t\tbreak;\n"
        "\t\tint parts[4];\n"
        "\t\tbestPartitions( ph == 0 ? 4 : 3, ph == 2 ? 8 : 4, parts );\n"
        "\t\tint mode = ph == 0 ? 7 : ( ph == 1 ? 3 : 1 );\n"
        "\t\tfor ( int k = 0; k < 4 && bestErr > 0; k++ )\n"
        "\t\t\tmode2sub( mode, parts[k] );\n"
        "\t}"
    )
    new_p2 = (
        "\t{\n"
        "\t\tif ( bestErr > 0 ) {\n"
        "\t\t\tint parts[4];\n"
        "\t\t\tbestPartitions( 4, 4, parts );\n"
        "\t\t\tfor ( int k = 0; k < 4 && bestErr > 0; k++ )\n"
        "\t\t\t\tmode2sub( 7, parts[k] );\n"
        "\t\t}\n"
        "\t\tif ( opaque && bestErr > 0 ) {\n"
        "\t\t\tint parts[4];\n"
        "\t\t\tbestPartitions( 3, 4, parts );\n"
        "\t\t\tfor ( int k = 0; k < 4 && bestErr > 0; k++ )\n"
        "\t\t\t\tmode2sub( 3, parts[k] );\n"
        "\t\t}\n"
        "\t\tif ( opaque && bestErr > 0 ) {\n"
        "\t\t\tint parts[4];\n"
        "\t\t\tbestPartitions( 3, 8, parts );\n"
        "\t\t\tfor ( int k = 0; k < 4 && bestErr > 0; k++ )\n"
        "\t\t\t\tmode2sub( 1, parts[k] );\n"
        "\t\t}\n"
        "\t}"
    )
    assert old_p2 in glsl, "Pass 2 phase loop not found in lodgen_bc7.glsl"
    glsl = glsl.replace(old_p2, new_p2)

    for old_f, new_f in [
        ("float det = A * C - B * B;", "precise float det = A * C - B * B;"),
        ("vec4 e0 = clamp( m + tmin * v / sw, 0.0, 255.0 ) * on;", "precise vec4 e0 = clamp( m + tmin * v / sw, 0.0, 255.0 ) * on;"),
        ("vec4 e1 = clamp( m + tmax * v / sw, 0.0, 255.0 ) * on;", "precise vec4 e1 = clamp( m + tmax * v / sw, 0.0, 255.0 ) * on;"),
        ("float r2 = dot( y, y ) - t * t;", "precise float r2 = dot( y, y ) - t * t;"),
        ("float s = quickErr( ALL & ~m1, nc, levels ) + quickErr( m1, nc, levels );", "precise float s = quickErr( ALL & ~m1, nc, levels ) + quickErr( m1, nc, levels );"),
    ]:
        assert old_f in glsl, f"Float line not found: {old_f}"
        glsl = glsl.replace(old_f, new_f)

    tmp_comp = os.path.join(TRASH, "hlod_bc7_vk.comp")
    tmp_spv = os.path.join(TRASH, "hlod_bc7_vk.spv")
    with open(tmp_comp, "w", encoding="utf-8", newline="\n") as f:
        f.write(glsl)

    run([GLSLANG, "--target-env", "vulkan1.2", "-V", "-Os", "--spirv-val", "-o", tmp_spv, tmp_comp])
    out_h = os.path.join(OUT_DIR, "hlod_bc7.spv.h")
    run([sys.executable, "-I", SPV_HDR, tmp_spv, "hlod_vk_bc7_spv", out_h])

def build_hlsl_spv(name, profile):
    src = os.path.join(ROOT, "res", "shaders", "features", "far-lod", f"{name}.hlsl")
    tmp_spv = os.path.join(TRASH, f"{name}.spv")
    out_h = os.path.join(OUT_DIR, f"{name}.spv.h")
    run([DXC, "-spirv", "-fspv-target-env=vulkan1.2", "-T", profile, "-E", "main", "-O3", "-Fo", tmp_spv, src])
    run([sys.executable, "-I", SPV_HDR, tmp_spv, f"hlod_vk_{name}_spv", out_h])

if __name__ == "__main__":
    build_bc7_spv()
    build_hlsl_spv("hlod_ray_rt", "cs_6_5")
    build_hlsl_spv("hlod_ray_bvh", "cs_6_0")
    print("ALL_SPV_BUILT=OK")
