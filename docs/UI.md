# UI

Two layers:

- **Documents** (RmlUi): screens, menus, results, settings. HTML/CSS-like files in `assets/ui/`
  (`*.rml` + `*.rcss`), bound to the game state, hot-reloaded, clickable by id in scenarios.
- **Immediate mode** (`gamic/ui.h`): HUD bits and in-world labels drawn from code every frame
  (see CLAUDE.md "Writing game code").

## Documents

On by default; `set(GAMIC_WITH_RMLUI OFF)` before `add_subdirectory(gamic)` builds a game without them.

```html
<!-- assets/ui/menu.rml -->
<rml>
<head><link type="text/rcss" href="menu.rcss"/></head>
<body data-model="game">
  <h1>LIVE WIRE</h1>
  <p id="best" data-if="best_score > 0">Best {{ best_score }}</p>
  <input type="range" min="0" max="10" data-value="volume"/>
  <button id="play" data-event-click="action('play')">Play</button>
  <button id="hard" data-event-click="action('difficulty', 2)">Hard</button>
</body>
</rml>
```

```cpp
struct MyGame {
    int best_score = 0, volume = 5, difficulty = 1;
    uint32_t menu = 0;
    void init(Game& g) { g.ui_show(menu = g.ui_document("ui/menu.rml")); }   // documents start hidden
    void update(Game& g) {
        for (const UiAction& a : g.ui_actions()) {
            if (a.is("play")) start(g), g.ui_show(menu, false);
            if (a.is("difficulty")) difficulty = int(a.number(0));
        }
    }
};
```

- **Data model `game`** = your reflected state. Bound: i32/u32/u64, f32, bool, `char[N]` strings
  (enum fields as their names). Use `{{ field }}`, `data-if`, `data-class-x="expr"`,
  `data-style-width="..."`, and two-way `data-value` on inputs (writes the state inside the tick).
  Fixed arrays of those (`int ticks[4]`, and strings: `char names[8][24]`) bind as arrays: `data-for="t : ticks"` (with `it_index`),
  `ticks[2]`, `ticks.size`. For lists of records use parallel arrays (`float bar_h[16]; int bar_kind[16];`
  then `bar_kind[it_index]` inside the loop) and a count or a zero entry to stop (`data-if`).
  Not bound: vectors, colors, handles, entities.
- Each tick the engine re-evaluates only the bindings of fields whose bytes changed (cheap to keep big
  string fields around; a field that changes every tick re-lays out its document every tick).
- **Engine values** in the model: `safe_left/top/right/bottom`, the safe-area insets in virtual px
  (notch, home indicator; 0 on desktop), e.g. `data-style-top="(safe_top > 14 ? safe_top : 14) + 'px'"`.
  Code-drawn HUD: `g.safe`/`v.safe`; `ui::Ui::anchor` already keeps clear of them.
- **Actions**: `data-event-click="action('name', arg1, arg2)"` → `g.ui_actions()` this tick
  (`a.is("name")`, `a.number(i)`, `a.text(i)`, `a.element()`). Clicks are processed inside the
  tick from the per-tick pointer, so they are deterministic and replay in scenarios.
- **Time**: transitions/animations run on simulation time (deterministic screenshots).
- **Enter / leave transitions** (screens, pop-ups; engine `ui/ui_transitions.cpp`, `testbed_ui_transitions`): a
  document shown with `ui_show` starts from its `.ui-enter` style and animates to its normal one; hidden, it gets
  `.ui-leave`, takes no pointer, and stays drawn until the transitions that class changes have run. Pop-ups inside a
  document: `data-attr-show="expr"` instead of `data-if` (the same enter / leave; display: none once gone). Style
  them in RCSS, e.g. a screen that fades in from 104%:
  `body { transition: opacity transform 0.3s cubic-out; } body.ui-enter { opacity: 0; transform: scale(1.04); }
  body.ui-leave { opacity: 0; }` and a card that pops: `#card { transition: transform 0.3s back-out; }
  .ui-enter #card, .ui-leave #card { transform: scale(0.85); }`. A document without these styles shows and hides at
  once. Dumps already count a leaving document or pop-up as hidden (`visible: false`) while it animates out.
- **Fonts**: every `assets/fonts/*.ttf|otf` is loaded; use the font's **family name** in
  `font-family` with `font-weight` (e.g. `Orbitron` + `900`; `assets/manifest.json` lists each file's family and weight).
- **Hot reload**: editing anything under `assets/ui/` reloads open documents (windowed).

## Testing

- Scenario input `{"frame": 10, "click": "#play"}` presses the element's center at frame 10 and
  releases it at 11 (fails with the list of known ids if it is missing or hidden).
- The dump has `/ui/documents/<path>/visible` (escape `/` in the path as `~1`) and
  `/ui/elements/<id>/{visible,text,document}` for every element with an id.
- `gamic --validate` loads every `assets/ui/**/*.rml` and reports RmlUi errors and warnings
  (unknown properties, bad bindings, missing images). Documents in `assets/ui/<game>/` are checked
  only for that game (useful when several games share one assets folder).

## RmlUi vs browser HTML/CSS

RmlUi is a subset with its own extensions ([RmlUi docs](https://mikke89.github.io/RmlUiDoc/)):

- Root element is `<rml>`, stylesheets are `.rcss` linked with `type="text/rcss"`.
- No default styles: `display: block` must be set on block elements (div, p, h1...); there is no
  user-agent stylesheet.
- Layout: block, inline, `flex` (most of flexbox), absolute/relative positioning, tables.
  **No CSS grid, no floats beyond the basics, no `calc()`**. Bare text directly inside a flex
  container is dropped: wrap it (`<label class="row"><input .../><span>Autoplay</span></label>`).
- Units: `px`, `dp` (density-independent px; prefer it), `em`, `rem`, `%`, `vw`/`vh`.
- No JavaScript: interaction is data bindings + `action(...)` events.
- Effects: `font-effect: glow(2dp #fff) | outline(1dp #000) | shadow(2dp 2dp #000)`,
  `decorator: image(...) | ninepatch(...)`, transitions and `@keyframes` animations. Image
  decorators tile with `repeat` (`decorator: image(stripe.png repeat); image-color: #5ad1ff;` gives
  tinted stripes, the stand-in for `repeating-linear-gradient`).
- Inputs: `<input type="range|text|checkbox|radio">`, `<select>`; sliders are styled through
  `slidertrack`, `sliderbar`, `sliderarrowdec/inc` children.
- Colors accept `#rrggbbaa`.
- Circles: `border-radius` takes lengths, not percentages (`border-radius: 42dp` on an 84dp box). A
  bound size (`data-style-width`) needs a bound radius too (`data-style-border-radius="(s / 2) + 'dp'"`).
- Bound positions: centre a variable-size element inside a fixed box with positive offsets
  (`data-style-left="(120 - s / 2) + 'dp'"` in a 240dp box); negative bound left/top and bound margins
  did not apply in practice.
- Data expressions need a leading zero on decimals (`0.25`, not `.25`); `--validate` reports the
  expression that failed to parse.
- Every shown document's `body` and full-screen layers take the pointer even when transparent: a
  document drawn over another (a HUD, an overlay) swallows clicks meant for the one below. Give purely
  visual layers `pointer-events: none`. Scenario `click` checks this and fails naming what covers the
  element.
- Scroll containers (`overflow-y: auto`) need a styled scrollbar: RmlUi has no default size for
  `scrollbarvertical`, and unstyled it takes the content's width (flex rows collapse to a sliver as
  soon as the list overflows). Give it a width: `scrollbarvertical { width: 10dp; }` plus
  `slidertrack` / `sliderbar` colors.
- Scroll containers scroll by dragging (touch-style, mouse too): a press that moves more than 10 px
  inside one scrolls it instead of clicking, and it coasts after release with iOS's deceleration (engine
  `ui/ui_scroll.cpp`; `testbed_ui_scroll`). `overflow-x: auto` strips scroll sideways the same way
  (`testbed_ui_hscroll`); a drag goes to the nearest container along its main direction, so a sideways strip
  inside a vertical list (or the reverse) each takes its own drags. Hide a strip's bar with
  `scrollbarhorizontal { height: 0; }`. Past either end it stretches like iOS (rubber-band resistance while
  dragged, a spring back on release, a bounce when coasting runs into the end; `testbed_ui_bounce`): the
  container's length is pinned and its padding at that end grows meanwhile. Dumps give each scroll
  container's `scroll_top` (vertical) or `scroll_left` (horizontal) and `overscroll` (+ past the top / left,
  - past the bottom / right) under `/ui/elements/<id>`.
- Pixel-art icons: put sheet cells in an RCSS `@spritesheet` (`src: ../../textures/icons.png; sword: 0px 0px 32px 32px;`)
  and draw them with `decorator: image(sword)` (the image decorator itself takes no sub-rect). With `"pixel_ui": true` in
  `config/display.json` UI images are sampled nearest, so they stay hard-edged at any size (`testbed_pixel_ui`).
- **Not supported by Gamic's renderer yet** (they need render-interface shaders and offscreen layers):
  `box-shadow`, gradient decorators (`linear-gradient`, `radial-gradient`, `conic-gradient`),
  `filter`/`backdrop-filter`. Use background colors, borders, images and `font-effect` instead.

## Text fields

`<input type="text">` (and `password`, `<textarea>`) take typing: bind them two-way to a `char[N]` with
`data-value`. Typing is per tick like the pointer: a click focuses the field, then typed text and the editing keys
(Backspace, Delete, Left, Right, Home, End, Enter) reach it at the next tick. While a text field has focus the engine
turns the OS text input on (the on-screen keyboard on phones) and the keyboard stops driving game actions, so
typing "wasd" does not walk. Scenarios: `{"frame": N, "click": "#field"}`, then `{"frame": N, "text": "AB12"}` and
`{"frame": N, "key": "Backspace"}` (testbed_typing.json).

## Gamepad navigation

`g.ui_navigate(Game::Nav::Up/Down/Left/Right/Accept)` moves a focus between focusable elements and clicks the
focused one (wire it to the d-pad / stick and A while a menu is open). Mark buttons and cards focusable with RCSS
`tab-index: auto; nav: auto;` and style `:focus` (a ring). The first move focuses the first focusable element of
the topmost shown document; a direction with no `nav` rule (or nothing that way) steps through document order.

## Languages

UI documents translate their static text through the game's string table (`g.set_language(lang)` loads
`assets/i18n/<lang>.json`, an object from the English text to its translation). Text nodes are matched whole
(surrounding whitespace kept), so keep a translatable phrase in one element; text with `{{ bindings }}` isn't
translated (fill those fields with `g.tr(...)` in code). Glyphs a document's font lacks (Japanese, Korean) come
from display.json `"fallback_fonts"`.
