"""pbrm_v7_fixture.py -- the one PBRM writer the PBR gate fixtures share
(pbr_r1/r3/r4_fixtures.py), PBRM v7 key names (IMPOSTORSSS3, 2026-12-08).

The fixtures are written with the names the authoring tool uses (overrideRoughness,
specularWeight, ...) and every slot value is renamed here to its OpenPBR v7 name
(keymap7/map.tsv, the rows of the slots the fixtures use). NifSkope reads ONLY
the v7 names, so a key without a row here is a fixture bug: rename() raises
rather than writing a key the reader would ignore and default.

Sabotage (the red control every suite must show):
    PBRM_FIXTURE_SABOTAGE=<v7 key>   that ONE key is written under its OLD name,
                                     which the reader ignores -> the default is read.
Envelope 6, schemaVersion 6, requirements ["standard.openPbrNames"], as the editor
writes a converted file.
"""
import json, os, struct

# slot suffix (primary<Slot>/secondary<Slot>/...) -> {old name: v7 name}
V7 = {
    "BaseColor": {"overrideColor": "base_color_override", "color": "base_color",
                  "overrideOpacity": "geometry_opacity_override", "opacity": "geometry_opacity",
                  "tint": "base_color_tint", "scale": "base_color_scale", "blend": "base_layer_blend",
                  "diffuseRoughness": "base_diffuse_roughness"},
    "Normal": {"overrideNormal": "geometry_normal_override", "normal": "geometry_normal",
               "overrideHeight": "geometry_height_override", "height": "geometry_height",
               "strength": "geometry_normal_strength", "alphaCarries": "geometry_normal_alpha_carries"},
    "Rmaos": {"overrideRoughness": "specular_roughness_override", "roughness": "specular_roughness",
              "overrideMetallic": "base_metalness_override", "metallic": "base_metalness",
              "overrideAo": "ambient_occlusion_override", "ao": "ambient_occlusion",
              "overrideSpecularWeight": "specular_weight_override", "specularWeight": "specular_weight"},
    "SpecularColor": {"overrideColor": "specular_color_override", "color": "specular_color",
                      "overrideIor": "specular_ior_override", "ior": "specular_ior", "iorMax": "specular_ior_max"},
    "Emissive": {"overrideColor": "emission_color_override", "color": "emission_color",
                 "overrideMask": "emission_mask_override", "mask": "emission_mask",
                 "alphaTintMask": "emission_alpha_tint_mask", "luminance": "emission_luminance"},
    "TintMask": dict([("overlap", "tint_overlap")]
                     + [(k + c, "tint_%s_%s" % (n, c.lower())) for c in "RGBA"
                        for k, n in (("color", "color"), ("mask", "mask"))]
                     + [("overrideMask" + c, "tint_mask_%s_override" % c.lower()) for c in "RGBA"]),
}
SABOTAGE = os.environ.get("PBRM_FIXTURE_SABOTAGE", "").strip()
_known = {v for t in V7.values() for v in t.values()}
if SABOTAGE and SABOTAGE not in _known:
    raise SystemExit("PBRM_FIXTURE_SABOTAGE=%s is not a v7 key these fixtures write" % SABOTAGE)
SABOTAGED = []   # the files the sabotage actually landed in (a sabotage that lands nowhere is refused)


def rename(slot, values):
    kind = next((k for k in V7 if slot.endswith(k)), None)
    if kind is None:
        raise KeyError("no v7 rows for slot %s" % slot)
    out = {}
    for k, v in values.items():
        if k not in V7[kind]:
            raise KeyError("%s.%s has no v7 name in pbrm_v7_fixture.V7" % (slot, k))
        n = V7[kind][k]
        if n == SABOTAGE:
            out[k] = v          # the old name: the v7 reader ignores it
            SABOTAGED.append(slot + "." + k)
        else:
            out[n] = v
    return out


def envelope(doc):
    """doc: schema-less material with old-name slot values; returns the PBRM bytes."""
    d = {"schema": "FO4.PBRM.Material", "schemaVersion": 6, "requirements": ["standard.openPbrNames"]}
    d.update(doc)
    for uvk in ("primaryUv", "secondaryUv", "tertiaryUv"):
        uv = d.get(uvk)
        if isinstance(uv, dict):
            d[uvk] = {s: dict(o, values=rename(s, o.get("values", {}))) for s, o in uv.items()}
    payload = json.dumps(d, separators=(",", ":")).encode("utf-8")
    return b"PBRM" + struct.pack("<II", 6, len(payload)) + payload


def check_sabotage():
    """Call at the end of a generator: a requested sabotage must have landed."""
    if SABOTAGE:
        if not SABOTAGED:
            raise SystemExit("REFUSED: PBRM_FIXTURE_SABOTAGE=%s landed in no fixture" % SABOTAGE)
        print("SABOTAGE %s written under its old name in %d slot(s)" % (SABOTAGE, len(SABOTAGED)))
