# Notice

## Copyright and licence

Copyright (C) 2026 The Pantheon authors.

Every plugin and app in this repository (Themis Verdict, Hephaestus Forge, Harmonia Pitch, Iris Prism, Atlas Span, Hestia Space, Aegis Ceiling, Apollo Curve, Hera Bond, Castor Pair, Nemesis Hush, Dionysus Warmth, Hermes Level, Selene Poly, Echo Repeat, Aether Hall, Orpheus Pitch Editor, Olympus Studio) and the code they share is free software: you can
redistribute it and/or modify it under the terms of the **GNU Affero General Public License, version 3 or (at your option)
any later version**. The full text is in [LICENSE](LICENSE).

The plugins are distributed in the hope that they will be useful, but **WITHOUT ANY WARRANTY**; without even the implied
warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the licence for details. In particular, Themis only
measures audio and gives advice from those measurements; it is a monitoring aid, not a certification or a guarantee that a
master will pass any delivery specification, and you are responsible for the decisions you take with any of these tools.

## Forks must give credit

You may fork this repository, change it and share it, under the AGPL. Under section 7(b) and (c) of that licence the copyright holders add these terms
for the original work here. Whoever passes on this work, or a work based on it, changed or not, as source or as a build, must preserve this author attribution:

> Based on Pantheon by sakan811 (<https://github.com/sakan811/pantheon-suite>)

A reasonable place is this file or another notice file that comes with the work and, where the work shows legal notices in its interface, those too. Do
not misrepresent where the work comes from. The licence itself also asks you to keep the copyright lines of the source files, and to say that you
changed the work and when (sections 4 and 5). These terms do not cover third-party software, which keeps its own.

## This repository is source only

No compiled plugin is published from this repository. Releases (version tags such as v1.0.0, with notes) are source only: the
source archives GitHub generates for a tag, and no attached binaries. To use a plugin, build it yourself (see its README in
`plugins/<name>/`). If you give a build to somebody else, the AGPL applies to you: you must offer them the corresponding source
code of what you built, including your changes.

## Third-party software

Everything under `plugins/` and `shared/` is original work. No third-party source code, fonts, images, samples or presets are
copied into this repository: the interfaces are drawn from code, and the curves, device responses and presets are
hand-authored, except two guitars whose numbers were [fitted to recordings](#recordings-measured-for-selene). Where a plugin's README cites a source for an idea, it is a reference, not code.

**JUCE** (<https://juce.com>) is downloaded at configure time by CMake (`FetchContent`; the version is set in
[cmake/Juce.cmake](cmake/Juce.cmake)) and is **not** redistributed in this repository. JUCE is dual-licensed under the AGPLv3
and a commercial licence; the plugins use it under the AGPLv3, which is why they are themselves licensed under the AGPLv3. If
you want to use this code in a closed-source product you need a JUCE commercial licence and the permission of the copyright
holders. JUCE bundles further components (the VST®3 SDK, the Audio Unit SDK, FLAC, Ogg Vorbis, zlib, HarfBuzz and others) under
their own licences; they are listed in JUCE's own [LICENSE.md](https://github.com/juce-framework/JUCE/blob/master/LICENSE.md)
and apply to any binary you build.

## Recordings measured for Selene

The nylon and steel guitars of Selene Poly are a physical model whose constants (`handsOf` and the guitars' `StringSpec` in `plugins/selene/Source/DSP/Strings.h`) were fitted to recordings. **No recording is in this repository or in the plugin**, only the numbers.

- Steel guitar: **GuitarSet** by Q. Xi, R. Bittner, J. Pauwels, X. Ye and J. P. Bello, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).
- Nylon guitar: single notes of three sampled guitars. The main one is quartertone's *classicalguitar-multisampled* on Freesound, as passed on by [tonejs-instruments](https://github.com/nbrosowsky/tonejs-instruments) (N. Brosowsky, samples [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)); ten notes are from the General MIDI sound fonts FluidR3 GM ([CC BY 3.0](https://creativecommons.org/licenses/by/3.0/us/)) and MusyngKite ([CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/)), as passed on by [midi-js-soundfonts](https://github.com/gleitz/midi-js-soundfonts), which gives those licences. They were measured, not adapted.

## Ardour (reference for Olympus)

Olympus ([its rules](apps/olympus/docs/RULES.md)) takes the design of its engine's foundations from **Ardour** (<https://ardour.org>, GPL-2.0-or-later, copyright its authors; source at <https://github.com/Ardour/ardour>): time, processing graph, disk I/O, transport, regions, mixer and export. **No Ardour code is in this repository.** A file copied from it keeps its own copyright and licence header, is used under the "or any later version" grant (so under the AGPL here), and is listed in this section, with the files and the commit, in the same commit that adds it. A local checkout is read for reference only, in the git-ignored `third_party/`, and is never built or run.

## Third-party plugins hosted by Olympus

Olympus Studio (`apps/olympus`) hosts VST3 plugins and, on macOS, Audio Units, through the plugin host code of JUCE. It loads the
plugins found on the machine it runs on, at run time, from the system's plugin folders and the folders the user chooses. Nothing of them is
bundled: this repository does not contain, download or redistribute any third-party plugin, and Olympus links none of their code. The
plugins stay under their own licences. The scan reads them on the user's machine (see [apps/olympus/README.md](apps/olympus/README.md)).

The code that does the hosting may be used and combined with this repository's licence. This is the maintainer's reading of the licence texts that
come with the JUCE version of [cmake/Juce.cmake](cmake/Juce.cmake), not legal advice:

- **JUCE's own host code** is used under the AGPLv3, like the rest of JUCE (see Third-party software above).
- **VST3:** the VST3 SDK in JUCE is under the MIT licence (copyright Steinberg Media Technologies GmbH), and the JSON reader inside it is in the public
  domain. Both are compatible with the AGPLv3.
- **Audio Units:** hosting uses the frameworks of macOS and no SDK code. Apple's Audio Unit SDK (Apache License 2.0, compatible with version 3 of the
  GPL and the AGPL) is compiled only into the Audio Units built from this repository.

**If you give a build to somebody else,** include the copyright and licence notices of these components with it, besides the source code the AGPL asks
for. Do not bundle plugins whose licence is not compatible with the AGPL: the Free Software Foundation regards a program and the plugins it loads, when they
call each other and share data, as [one combined program](https://www.gnu.org/licenses/gpl-faq.html#GPLPlugins). Loading such a plugin on your own
machine, without passing the combination on, is not restricted by the AGPL (section 2 of [LICENSE](LICENSE)); the plugin's own licence still applies.

VST is a registered trademark of Steinberg Media Technologies GmbH, and Audio Units is a trademark of Apple Inc. (see Trademarks below).

## Trademarks

Product and company names are the property of their owners and are used here only to describe what the plugins work with or
what a statement is about. This project is **not affiliated with, endorsed by or sponsored by** any of them.

- VST is a registered trademark of Steinberg Media Technologies GmbH.
- Audio Units, macOS and Apple Silicon are trademarks of Apple Inc.
- JUCE is a trademark of Raw Material Software Limited.
- FL Studio, FabFilter and Pro-Q, iZotope and Ozone, and Ableton and Ableton Live, where a README names them, are trademarks
  of their respective owners.

"Themis Verdict", "Hephaestus Forge", "Harmonia Pitch", "Iris Prism", "Atlas Span", "Hestia Space", "Aegis Ceiling", "Apollo Curve", "Hera Bond", "Castor Pair", "Nemesis Hush", "Dionysus Warmth", "Hermes Level", "Selene Poly", "Echo Repeat", "Aether Hall", "Orpheus Pitch Editor" and "Olympus Studio" are the names of the plugins and the app in this repository. If you publish a fork or a
build, give it a name of your own where that could be confused with another product.
