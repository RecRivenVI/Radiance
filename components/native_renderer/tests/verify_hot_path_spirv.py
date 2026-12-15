"""Validate the built-in World PT hot paths and guard their SPIR-V size."""

import argparse
import json
import os
import re
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile


# The optimizer and front end both affect the byte counts, even with unchanged GLSL.
REFERENCE_BUILD = (
    "shaderc v2026.1 v2026.1",
    "spirv-tools v2026.1 v2022.4-1089-gfbe4f3ad",
    "glslang 11.1.0-1366-gf0bd0257",
)
COMMON = {
    "MCVR_SHARC_AUDIT": "0",
    "RADIANCE_COVERAGE_MODE": "2",
    "RADIANCE_SER_MODE": "0",
    "VPT_MATERIAL_STATE_BINDING": "3",
    "VPT_OUTPUT_WRITE_MASK": "1",
    "VPT_RECONSTRUCTION_GUIDES": "1",
    "VPT_STAGED_OPTICAL_GUIDES": "1",
}
SHARC_QUERY = {"USE_SHARC": "1", "SHARC_QUERY": "1"}
IMAGING_HIT = {"RADIANCE_SHARC_HIT_QUERY": "1"}
SECONDARY_HIT = {**IMAGING_HIT, "VPT_SECONDARY_ONLY": "1"}
STAGED_WORLD = {**SHARC_QUERY, "VPT_SPARSE_GUIDE_WRITER": "1"}
SPARSE_GUIDES = {"VPT_SPARSE_GUIDE_READER": "1"}
COVERAGE_BACKGROUND = {"VPT_COVERAGE_BACKGROUND_READER": "1", "VPT_SPARSE_GUIDE_TRACE": "1"}
STAGED_COVERAGE = {**STAGED_WORLD, "VPT_STAGED_COVERAGE_BACKGROUND": "1"}
DETERMINISTIC = {"VPT_TRANSPARENT_SPLIT_MODE": "uint(0)"}
VARIANTS = {
    # Layered variants include every image write behind the runtime output mask,
    # including all six optical guides exported to NRD.
    "world.rgen": ("world.rgen", STAGED_COVERAGE),
    "default.rchit": ("default.rchit", IMAGING_HIT),
    "default.rchit (secondary)": ("default.rchit", SECONDARY_HIT),
    "default.rahit": ("default.rahit", IMAGING_HIT),
    "default.rahit (secondary)": ("default.rahit", SECONDARY_HIT),
    "shadow.rahit": ("shadow.rahit", IMAGING_HIT),
    "optical_guides.rgen": ("optical_guides.rgen", SPARSE_GUIDES),
    "coverage_background.rgen": (
        "coverage_background.rgen",
        {**SHARC_QUERY, **COVERAGE_BACKGROUND},
    ),
    "world.rgen (NRD stochastic)": ("world.rgen", {**STAGED_WORLD, "RADIANCE_COVERAGE_MODE": "0"}),
    "optical_guides.rgen (NRD stochastic)": (
        "optical_guides.rgen", {**SPARSE_GUIDES, "RADIANCE_COVERAGE_MODE": "0"},
    ),
    "world_primary.rgen": ("world_primary.rgen", STAGED_COVERAGE),
    "world_primary.rgen (NRD stochastic)": ("world_primary.rgen", {**STAGED_WORLD, "RADIANCE_COVERAGE_MODE": "0"}),
    "world_secondary.rgen": ("world_secondary.rgen", SHARC_QUERY),
    "world_primary.rgen (deterministic)": ("world_primary.rgen", {**STAGED_COVERAGE, **DETERMINISTIC}),
    "world_secondary.rgen (deterministic)": ("world_secondary.rgen", {**SHARC_QUERY, **DETERMINISTIC}),
    "world_secondary.rgen (SER NV)": ("world_secondary.rgen", {**SHARC_QUERY, "RADIANCE_SER_MODE": "2"}),
    "world_secondary.rgen (deterministic, SER NV)": (
        "world_secondary.rgen", {**SHARC_QUERY, **DETERMINISTIC, "RADIANCE_SER_MODE": "2"},
    ),
    "coverage_surface.rgen": ("coverage_surface.rgen", COVERAGE_BACKGROUND),
    "coverage_background.rgen (secondary)": (
        "coverage_background.rgen", {**SHARC_QUERY, **COVERAGE_BACKGROUND, "VPT_COVERAGE_SECONDARY": "1"},
    ),
    "coverage_background.rgen (secondary, SER NV)": (
        "coverage_background.rgen",
        {**SHARC_QUERY, **COVERAGE_BACKGROUND, "VPT_COVERAGE_SECONDARY": "1", "RADIANCE_SER_MODE": "2"},
    ),
}


def attribute_definitions(pack):
    definitions = {}
    for attribute in json.loads((pack / "configs.json").read_text(encoding="utf-8"))["attributes"]:
        kind = attribute["type"]
        selection = attribute["default_value"]
        value = selection
        if kind == "bool":
            value = str(int(selection == "render_pipeline.true"))
        elif kind.startswith("enum:"):
            value = str(kind.removeprefix("enum:").split("-").index(selection))

        define = attribute.get("define", {})
        if isinstance(define, str):
            definitions[define] = value
            continue

        expressions = {key: expr for key, expr in define.items() if isinstance(expr, str)}
        expressions.update(define.get(selection, {}))
        for key, expression in expressions.items():
            definitions[key] = re.sub(r"\bX\b", lambda _: value, expression)
    return definitions


def compiler_build(compiler):
    lines = subprocess.check_output([str(compiler), "--version"], text=True).splitlines()
    return tuple(line.strip() for line in lines if line.strip().startswith(("shaderc ", "spirv-tools ", "glslang ")))


def compile_validated(compiler, validator, pack, shader, definitions, output):
    subprocess.run(
        [str(compiler), "--target-env=vulkan1.4", "-O", f"-I{pack}",
         *(f"-D{key}={value}" for key, value in definitions.items()),
         str(pack / "world" / shader), "-o", str(output)],
        check=True,
    )
    subprocess.run(
        [str(validator), "--target-env", "vulkan1.4", "--scalar-block-layout", str(output)],
        check=True,
    )
    return output.stat().st_size


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--glslc", type=Path, required=True)
    parser.add_argument("--spirv-val", type=Path, required=True)
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--work-dir", type=Path, required=True)
    args = parser.parse_args()

    baselines = json.loads(args.baseline.read_text(encoding="utf-8"))
    if baselines.keys() != VARIANTS.keys() or any(type(size) is not int or size <= 0 for size in baselines.values()):
        parser.error("The baseline must list a positive SPIR-V byte count for every hot path.")
    reference = Path(os.environ.get("SPIRV_REFERENCE_GLSLC", args.glslc))
    build = compiler_build(reference)
    if build != REFERENCE_BUILD:
        parser.error(
            f"The SPIR-V size baseline requires {', '.join(REFERENCE_BUILD)}. "
            f"Found {', '.join(build)} at {reference}. Set SPIRV_REFERENCE_GLSLC to the glslc "
            "from spirv-reference-sdk in gradle/libs.versions.toml."
        )
    separate = not reference.samefile(args.glslc)
    print(f"SPIR-V size reference: {reference} ({', '.join(build)})", flush=True)
    if separate:
        print(f"Additional SDK validation: {args.glslc} ({', '.join(compiler_build(args.glslc))})", flush=True)
    args.work_dir.mkdir(parents=True, exist_ok=True)
    regressions = []
    with TemporaryDirectory(dir=args.work_dir) as directory:
        work = Path(directory)
        pack = work / "default"
        with ZipFile(args.pack) as archive:
            archive.extractall(pack)
        common = {**attribute_definitions(pack), **COMMON}
        for label, (shader, variant) in VARIANTS.items():
            output = work / (label + ".spv")
            definitions = {**common, **variant}
            if separate:
                sdk_size = compile_validated(args.glslc, args.spirv_val, pack, shader, definitions, work / "sdk.spv")
                print(f"SDK {label}: {sdk_size:,} B", flush=True)
            size = compile_validated(reference, args.spirv_val, pack, shader, definitions, output)
            baseline = baselines[label]
            growth = 100 * (size - baseline) / baseline
            print(f"{label}: {size:,} B (baseline {baseline:,} B, {growth:+.2f}%)", flush=True)
            if size * 100 > baseline * 103:
                regressions.append(f"{label} grew {growth:.2f}% ({baseline:,} B -> {size:,} B)")

    if regressions:
        raise SystemExit(
            "Hot-path SPIR-V size budget exceeded (maximum growth 3%):\n"
            + "\n".join(regressions)
            + f"\nUpdate {args.baseline.name} explicitly after validating the performance change."
        )


if __name__ == "__main__":
    main()
