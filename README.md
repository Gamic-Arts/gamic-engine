# vibe

A C++20 game engine built for fast iteration with LLM coding agents: hot-reloadable C++ gameplay,
deterministic headless runs, JSON scenarios with assertions, and PNG screenshots from the command line.

```bash
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
./build/dev/bin/vibe
```

Requires macOS (Metal), CMake ≥ 3.24, Ninja. Optional: `brew install ccache` for faster rebuilds.

- [CLAUDE.md](CLAUDE.md): commands, the verification loop, hot reload rules
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): how the pieces fit
- [docs/SCENARIOS.md](docs/SCENARIOS.md): headless test format

Window hotkeys: **F5** reload game · **F6** reset state · **F12** screenshot · **P** pause ·
**.** step one tick · **Esc** quit.
