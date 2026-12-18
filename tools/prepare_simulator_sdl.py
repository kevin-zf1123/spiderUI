#!/usr/bin/env python3
"""Prepare a separate SDL 3.4.22 tree for the Apple2 iPad simulator.

Use this tree only to exercise spiderUI's nonindexed, zero-base-instance draws.
The app on a physical device uses an unmodified build of SDL.
"""
import argparse
from pathlib import Path
import shutil


def adapt(source):
    # A zero base instance is expressible with the older Metal overload.
    def replace_once(text, initial, replacement):
        if text.count(initial) != 1:
            raise ValueError("Unexpected SDL Metal backend. Expected unmodified SDL 3.4.22.")
        return text.replace(initial, replacement)

    source = replace_once(
        source,
        "hasHardwareSupport = [device supportsFamily:MTLGPUFamilyApple3];",
        """// SPIDERUI_SIMULATOR_GPU
#if TARGET_OS_SIMULATOR
            hasHardwareSupport = [device supportsFamily:MTLGPUFamilyApple2];
#else
            hasHardwareSupport = [device supportsFamily:MTLGPUFamilyApple3];
#endif""",
    )
    draw = """        [metalCommandBuffer->renderEncoder
            drawPrimitives:SDLToMetal_PrimitiveType[primitiveType]
               vertexStart:firstVertex
               vertexCount:numVertices
             instanceCount:numInstances
              baseInstance:firstInstance];"""
    return replace_once(
        source,
        draw,
        """#if TARGET_OS_SIMULATOR
        if (!firstInstance) {
            [metalCommandBuffer->renderEncoder drawPrimitives:SDLToMetal_PrimitiveType[primitiveType]
                vertexStart:firstVertex vertexCount:numVertices instanceCount:numInstances];
            return;
        }
#endif
""" + draw,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Unmodified SDL 3.4.22 source directory")
    parser.add_argument("destination", type=Path, help="New simulator-only source directory")
    args = parser.parse_args()
    source = args.source.resolve(strict=True)
    destination = args.destination.resolve()
    if destination == source or source in destination.parents or destination.exists():
        parser.error("Choose a new directory outside the SDL source tree")
    path = Path("src/gpu/metal/SDL_gpu_metal.m")
    modified = adapt((source / path).read_text(encoding="utf-8"))
    shutil.copytree(source, destination, ignore=shutil.ignore_patterns(".git"))
    (destination / path).write_text(modified, encoding="utf-8")


if __name__ == "__main__":
    main()
