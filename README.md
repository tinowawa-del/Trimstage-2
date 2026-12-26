# TrimStage (Windows VST3)

Chain: input gain > HP/LP > comp 1 > comp 2 > 3-band EQ > shaper > HP/LP > output gain.

## Build without installing anything (GitHub)
1. Create a new GitHub repository and upload the contents of this folder, including `.github`.
2. Open the Actions tab, choose "Build Windows VST3", then "Run workflow".
3. Download the `TrimStage-Windows` artifact and copy `TrimStage.vst3` to `C:\Program Files\Common Files\VST3\`.
4. Rescan plugins in your DAW.

## Build on your own PC
Install Visual Studio 2022 (Desktop development with C++), CMake and Git, then run:

    cmake -B build -A x64
    cmake --build build --config Release

## Notes
- JUCE is licensed under AGPLv3 or a commercial licence. Check the terms before sharing builds.
- A/B/C slots last only while the plugin is loaded.
