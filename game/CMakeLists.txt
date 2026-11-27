# The game is a hot-reloadable shared library. It compiles against the header-only engine API and
# must not link engine code (everything goes through the VibeEngineAPI function table).
add_library(game SHARED src/game.cpp)
target_link_libraries(game PRIVATE vibe_game_api vibe_json)
set_target_properties(game PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
vibe_set_warnings(game)
