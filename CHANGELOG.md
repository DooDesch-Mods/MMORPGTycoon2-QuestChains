# Changelog

## 0.2.2

### Changed

- The Mods window of MT2 Mod Framework 0.10.0 and newer shows a game icon for Quest Chains.
- Short explanations next to the settings in the Mods window.

## 0.2.1

### Fixed

- Quests against monsters have the same name as in the Quests tab, for example **Kill the Spiders**. Before, the window said **Kill the monsters** for all of them.

## 0.2.0

Requires MT2 Mod Framework 0.8.0.

### Added

- The Quests tab of a quest giver shows which of its quests wait for another giver. The button **Quest Chains...** below opens the window at this giver.

### Changed

- Each quest in the window takes two lines instead of three.

## 0.1.1

### Changed

- The window follows the quest giver that you click in the world. While you pick the first quest, a click on a giver shows only the quests of that giver.
- Buttons say what they do: **Wait for a quest** and **Stop waiting** replace **Choose quest** and **Remove quest**. No button of this mod deletes a quest.
- **Start level** buttons show up only for quests that cover several levels.
- **Keep quests after a level-up** and **Never repeat a finished quest** are now only in the mod settings of the Mods window. Before, they were in two places.

## 0.1.0

First release. Requires MT2 Mod Framework 0.7.2 and game build 26719430.

### Added

- A quest can wait until the visitor finished a quest of another quest giver.
- A minimum level for each quest, inside the level range of its target.
- Visitors keep their running quests after a level-up.
- Visitors do not repeat finished quests.
- A window with your chains, all quest givers and a search.
