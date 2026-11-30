# enginetools

The engine recorder, bundled. Nothing here is ours.

acTweaker synthesises a car's engine sound rather than sampling it, because Automation's own
samples are licensed for use in Automation and BeamNG only. The exporter writes each car out
as an engine-sim script and that script has to be run and recorded, which used to mean the
user installing two separate programs and driving one of them by hand.

Neither program is needed. **ESRecorder is a window over `es/esrecord-lib.dll`**, a small
native library with a ten-function C API, and `acTweaker/esrecord.py` calls it directly. So
what is bundled is the library and the script tree it reads, and nothing else:

    es/esrecord-lib.dll     the recorder itself, 0.5 MB
    es/es/                  engine-sim's script library, and the five impulse responses
                            our generator can reference
    es/assets/part-library  parts the generated scripts import
    es/assets/main.mr       rewritten every time a car is staged
    es/assets/engines/      staged cars land here

Total 1.2 MB, against roughly 40 MB for a full ESRecorder release and 76 MB for engine-sim.

## Why this is the whole thing

The library's only imports are `KERNEL32`, `WINMM` and the Microsoft Visual C++ runtime.
FFmpeg, SDL, GLFW, OpenAL and Direct3D belong to engine-sim's *window*, and we never open one.
That matters beyond size: **the prebuilt engine-sim release cannot legally be redistributed**,
because it ships FFmpeg and Microsoft's *debug* Direct3D DLLs, which are not redistributable
under any licence. None of that is here.

The 4.6 MB of impulse responses in engine-sim's `assets/sound-library` is not here either.
The five our generator can actually emit - `mild_exhaust_0`, `mild_exhaust_0_reverb` and
`minimal_muffling_01/02/03` - total 256 KB and live inside `es/es/sound-library/new/`.

## The one thing this does not bring

The **Microsoft Visual C++ Redistributable (x64)**. Most machines already have it; a machine
that does not gets told exactly that rather than a loader error.

## Licences

Both projects are MIT, and both notices ship beside the files:

- `LICENSE-ESRecorder.txt` - Copyright (c) 2025 DDev247, https://github.com/DDev247/ESRecorder
- `LICENSE-engine-sim.txt` - Copyright 2022 AngeTheGreat (Ange Yaghi),
  https://github.com/ange-yaghi/engine-sim

ESRecorder vendors engine-sim, so distributing the library distributes both and both notices
are required. The script tree and impulse responses under `es/` come from ESRecorder's own
repository, whose LICENSE covers its contents.

## Optional, and separate

A full ESRecorder install still lets you record an unusual set of rpm points by hand, and
engine-sim lets you hear an engine before committing to a recording. acTweaker finds either
if you have it and does not need either. See `acTweaker/enginesim.py`.
