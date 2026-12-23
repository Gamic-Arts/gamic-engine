# Third-party notices

Gamic itself is under the [MIT licence](LICENSE). It downloads and builds against these libraries, at the versions
pinned in `cmake/Dependencies.cmake`; each keeps its own licence.

| Library | Used for | Licence | In shipped games |
|---|---|---|---|
| [Dawn](https://dawn.googlesource.com/dawn) and [emdawnwebgpu](https://github.com/google/dawn) | rendering (WebGPU) | BSD 3-Clause; bundles others, such as Abseil and SPIRV-Tools (Apache 2.0) | yes |
| [SDL 3](https://github.com/libsdl-org/SDL) | window, input, file dialogs | zlib, © Sam Lantinga | yes |
| [FreeType](https://freetype.org) | text | FreeType License (FTL) | yes |
| [RmlUi](https://github.com/mikke89/RmlUi) | screens and menus; bundles robin_hood and itlib (MIT) | MIT, © CodePoint Ltd, Shift Technology Ltd, the RmlUi Team and contributors | unless `GAMIC_WITH_RMLUI` is off |
| [miniaudio](https://github.com/mackron/miniaudio) | sound | public domain or MIT No Attribution | yes |
| [cgltf](https://github.com/jkuhlmann/cgltf) | glTF models | MIT, © Johannes Kuhlmann | yes |
| [nlohmann/json](https://github.com/nlohmann/json) | JSON | MIT, © Niels Lohmann | yes |
| [stb](https://github.com/nothings/stb) | images | public domain or MIT, © Sean Barrett | yes |
| [Dear ImGui](https://github.com/ocornut/imgui) | the inspector | MIT, © Omar Cornut | no |
| [doctest](https://github.com/doctest/doctest) | unit tests | MIT, © Viktor Kirilov | no |

Included in this repository:

- `cmake/CPM.cmake`: [CPM.cmake](https://github.com/cpm-cmake/CPM.cmake), MIT, © Lars Melchior and contributors
  (licence in the file).
- `assets/fonts/rajdhani-semibold.ttf`: Rajdhani, SIL Open Font License 1.1, © Indian Type Foundry
  (`assets/fonts/rajdhani-OFL.txt`).

## Shipping a game

Most of these licences ask you to include their copyright notice and licence text with the app, for example on a
credits screen. Take the full texts from the library versions you built with: they are in the download cache
(`~/.cache/CPM/<library>/`) and at the links above. Dawn's prebuilt packages don't contain one, so take
[its LICENSE file](https://dawn.googlesource.com/dawn/+/refs/heads/main/LICENSE) from its repository. FreeType also
asks for this line in the documentation: "Portions of this software are copyright © The FreeType Project
(www.freetype.org). All rights reserved." The Google Mobile Ads SDK, if a game adds it, has its own terms.
