# Changelog

Notable changes to `deki-fsm`. Engine and editor changes are in the
[engine changelog](https://github.com/dekiengine/deki-engine/blob/master/CHANGELOG.md).

A package's `minEngine` names the engine version it needs. Before 1.0 a
breaking change bumps the minor across the editor, the engine and every
package together, so a package with no changes of its own is still released
alongside one that has them.

## Unreleased

### Added
- **Four actions for games**: Key (wait for a key or look whether it is down),
  Touching (do two objects touch, without physics), Move (at a speed) and Next
  Frame, which a ring of actions needs.
- **Set Property writes a variable into a text**, after `value`: "Score: 3". It
  stopped the machine before.
- `FsmComponent` is an `INodeGraphHost`: a node editor inside a game can hand it
  a changed graph while it runs (`RunGraph`), see which actions it is doing
  (`IsNodeRunning`) and what stopped it (`GraphError`).

### Fixed
- `REGISTER_FSM_ACTION` works in a header, which is where a project's own action
  needs it: from a `.cpp` that nothing else uses, a board build left the action
  out and the machine stopped at it.

### Changed
- Needs deki-rendering and deki-input, for Touching and Key.
- Code moved off C idioms, with no change in behaviour: `[[maybe_unused]]` in
  place of `(void)x`, `()` in place of `(void)` in parameter lists.

## 0.60.0

### Changed
- Code moved off C idioms, with no change in behaviour: `[[maybe_unused]]` in
  place of `(void)x`, `()` in place of `(void)` in parameter lists.

## 0.40.0

### Changed
- `minEngine` 0.40.0: built against engine 0.40.0. A build of this package
  from before does not load and is rebuilt.

## 0.22.0

### Changed
- `minEngine` 0.22.0: built against engine 0.22.0. A build of this package
  from before does not load and is rebuilt.

## 0.19.0

### Changed
- `minEngine` 0.19.0: built against engine 0.19.0, whose component metadata records the package each class is in. A build of this package from before does not load and is rebuilt.

### Added
- Japanese, Simplified Chinese and Korean: `editor/lang/ja.json`, `zh.json`
  and `ko.json` translate the names, tooltips and enum values this
  package's components show in the Inspector.
- The package's editor text goes through the editor's translation (`Tr`), so
  it shows in the editor's language. Needs the editor release that adds
  `Localization.h`; raise `minEngine` to it when releasing.

## 0.18.2

### Fixed
- **Timed actions keep time when frames are long or uneven.** An action
  that finished part way through a frame let the next one in the flow start
  with the whole frame again, so a flow gained time at each step, and a long
  frame (a scene loading, a screenshot sent from the board) moved each machine
  on by a different amount: the logic demo's orbs, started a phase apart,
  bunched up. A finished Wait, Tween Property or delayed Send Event now passes
  on only the time it did not use, and one frame counts as at most a second.

## 0.18.0

### Changed
- `minEngine` 0.18.0. Reflection ABI 21: the package must be rebuilt.
- **Names follow the code style** (deki-engine/docs/codestyle): types, functions and enum values are PascalCase, constants kPascalCase, members m_PascalCase, locals and parameters camelCase. The code is formatted with clang-format 22.
- The functions the editor finds by name are PascalCase: DekiFsmRegisterComponents, DekiFsmGetAutoComponentCount, DekiFsmEnsureRegistered and the rest. Built against engine ABI 21; a build of this package from before does not load and is rebuilt.
- Renamed: `AssetTypeName` is `kAssetTypeName`; a node's `StaticNodeDisplayName` and `StaticNodeDescription` are `kStaticNodeDisplayName` and `kStaticNodeDescription`.

### Removed
- The former names from before 0.16.0 (bare class names, and deki-gpio's
  `DekiEsp32::ESP32PinSetup`). A scene that old is upgraded with 0.17 first.

## 0.17.0

### Changed
- `minEngine` 0.17.0. Reflection ABI 20: the package must be rebuilt.
- The asset file is read into an External Deki::Buffer while it is parsed,
  not a std::vector on the internal heap.

### Fixed
- A state machine asset loads on a device: its loader opened the path with
  `std::ifstream`, which cannot open `F:/` or `S:/`.
- **State machines run on a device.** The graph loader and the built-in
  actions registered themselves from static objects in files nothing else
  referenced, and a firmware links the game from an archive, so the linker
  dropped them: graphs failed with "No loader registered for asset type:
  FsmGraph" and then "a node with no registered runtime ops". Both are now
  registered by `DekiFsm_InitSystem()` (`FsmInit.h`), which the generated
  firmware and simulator code call, and by `DekiPlugin_Init` in the editor.
  A project's own `REGISTER_FSM_ACTION` in a file nothing else references
  still has this problem on a device.

### Added
- **One graph, many objects.** `FsmComponent.variableOverrides` gives this
  object its own starting values for the graph's variables, one `name=value`
  per entry. An unknown name or a value of the wrong type stops the machine.
- **Actions take numbers from variables.** Wait `secondsVariable`, Tween
  Property `toVariable` and `durationVariable`, Set Property `valueVariable`,
  Modify Property `operandVariable`: when set, the named Number variable's
  value, read as the action starts, replaces the typed literal. Together with
  the overrides, a behaviour such as a bobbing sine wave is one graph that
  every object tunes (deki-demo's `assets/fsm/bob.asset` replaces its C++
  Bobber this way).

## 0.16.0

### Changed
- **Moved into the `DekiFsm` namespace.** Every component was declared at global
  scope, which made its identity a bare class name — the name a scene file
  stores and the name the registry keys on — so two packages defining one name
  collided there with nothing to tell them apart. Each component carries
  `DEKI_FORMER_NAME` with the name it was saved under before, so existing
  scenes load unchanged and are written back qualified on the next save.
  Code naming these types needs the namespace: `using namespace DekiFsm;` or a
  qualified name.
- Enum properties are stored by name rather than by number, so appending to an
  enum or reordering one no longer changes what a saved scene means. Files
  written before this still read.
- `minEngine` 0.16.0. Reflection ABI 17: the package must be rebuilt.

## 0.15.0

### Changed
- No changes of its own. Released alongside engine 0.15.0 so `minEngine`
  tracks the engine version.
