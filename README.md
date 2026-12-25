# Quest Chains

> 🛟 **Need help or found a bug?** Get support at [support.doodesch.de/mmorpgtycoon2-questchains](https://support.doodesch.de/mmorpgtycoon2-questchains).

![Quest Chains - One quest waits for another](assets/brand/banner.png)

The game already runs the quests of one quest giver in order. Quest Chains adds the missing part: a quest can wait for a quest of a different quest giver, and level-ups no longer delete quests your visitors are working on.

## What it does

- **Chains between quest givers:** a quest opens only after the visitor finished a quest of another giver, also in another region. Visitors do not walk to a giver whose next quest is still closed to them.
- **Start level:** a quest opens later inside the level range that the game takes from the quest target. Quests for a single level have no such setting.
- **Keep quests after a level-up:** the game deletes a running quest when a visitor levels past it. With this option on, the visitor finishes it.
- **Never repeat a finished quest:** the game forgets finished quests at a level-up, and the visitor can take them again. With this option on, it remembers them.

Quest names, targets, kill counts and rewards stay in the Quests tab of the quest giver, where the game already lets you edit them.

Rules are saved with each world. **Keep quests after a level-up** and **Never repeat a finished quest** are on after the installation. Switch them off in the settings of Quest Chains in the Mods window.

## Install

Requires Windows x64, the Steam version of MMORPG Tycoon 2 and [MT2 Mod Framework](https://www.nexusmods.com/mmorpgtycoon2/mods/25) 0.8.0 or later.

1. Install MT2 Mod Framework.
2. Install the ZIP of [Quest Chains](https://www.nexusmods.com/mmorpgtycoon2/mods/34) with the [Vortex extension](https://www.nexusmods.com/site/mods/2465), or put the folder `doodesch.quest-chains` into `mods` in your Framework profile.
3. Start the game and load a world.

## Make a chain

1. Click the quest giver in the world whose quest has to wait, and open the **Quests** tab.
2. Choose **Quest Chains...** below the quest list. While the window is open, it follows the giver you click in the world.
3. Choose **Wait for a quest** on that quest, then pick the quest that comes first. A click on another quest giver in the world shows only the quests of that giver.

**Stop waiting** removes the condition. The quest itself stays.

For a list of all chains and quest givers, choose **Back** in the window, or open **Mods...**, select **Quest Chains** and choose **Open Quest Chains**.

The list leaves out every quest that would close a circle, because then nobody could start either quest.

![A click on another quest giver filters the list to its quests](assets/screenshots/quests-tab.png)

![The quests of a giver in the Quest Chains window](assets/screenshots/giver.png)

![A quest giver near the harbour](assets/screenshots/scene.png)

## Good to know

- A giver still hands out its own quests from top to bottom. A closed quest also holds back the quests below it at the same giver.
- A visitor who is too high for the first quest skips it and can take the next one. The chain never locks them out.
- When you delete the quest that comes first, the later quest is open again.
- Visitors keep quests they already have when you add a rule.
- Quest Chains works in singleplayer worlds. It switches itself off in a co-op session.
- To remove the mod, close the game and delete the folder `doodesch.quest-chains`. Your world still loads.
- Chains stay in the save while Quest Chains is off or removed.

## Build

Needs Visual Studio 2022 with C++, CMake and the [Framework source](https://github.com/DooDesch-Mods/MMORPGTycoon2-ModFramework).

```powershell
cmake -S . -B build -A x64 -DMT2FW_SOURCE=../MMORPGTycoon2-ModFramework
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## License

[Quest Chains License](LICENSE.md). Parts by other authors keep their own licenses, listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
