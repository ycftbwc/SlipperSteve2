# SlipperSteve2: the big picture

A Minecraft 1.8.9 client made for PvP on a weak laptop (Intel N5000).

✅ done and tested · 🧪 written, still being tested · 🔨 working on it · ⬜ not started · ❌ decided against

## 1. Foundation
- ✅ Joins 1.8.9 servers, loads the world, moves like vanilla (0 setbacks in the walking test)
- ✅ Combat, mining, placing, eating, blocking, bow, inventory clicks
- ✅ Own renderer with resource packs, Faithful 64x
- ✅ Every build is made and tested by GitHub, never on your laptop
- ⬜ A long session on a real server. Everything so far ran against my test server.

## 2. FPS
- ✅ Steady 120+ FPS on the big test map, 75+ in a crowded lobby
- ✅ Chunks, players and blocks you cannot see are skipped
- ⬜ Next round of speedups, measured before and after
- ⬜ Check that all the new looks did not cost FPS

## 3. Looks
- ✅ Shadows, water, clouds, sky, connected grass, 3D logs
- ✅ Item models in the hand and on the ground, block damage, fire, skins and capes
- 🧪 Ice and glass fixed
- 🧪 Real Minecraft particles, bubbles that face you
- 🧪 Text on signs, maps, player heads, paintings, horses, lightning, XP orbs
- 🧪 Motion blur, blur behind menus, saturation, brightness, block outlines
- ⬜ Shader look compared with BSL, Complementary and Sildur's

## 4. Players and animations
- ✅ 1.7 animations, Fresh Moves
- 🧪 Jumping, landing, leaning, bending knees and elbows
- 🧪 Cloth capes, 3D skin layers
- 🧪 Hurt cam to the side you were hit on, own hit color

## 5. Screens and HUD
- ✅ Hotbar, hearts, food, scoreboard, player list, boss bar, titles
- 🧪 Menus: pause, settings, key binds, server list, HUD editor, death, signs
- 🧪 Chat with colors, links, heads and history
- 🧪 Chests, shops and crafting tables that look like the resource pack
- 🧪 Real-time clock, day and night that follow your clock

## 6. Sound
- ✅ Vanilla sounds, no echo, volume 30
- 🧪 Server sounds (they were never played before)

## 7. BedWars
- 🧪 Compass needle points at its target
- ⬜ Shops, fireballs, pearls, bridge eggs, milk, potions, TNT, wool, beds: check each one

## 8. Mods
- ✅ All mods of your packs, Lunar, CraftRise and SonOyuncu read and sorted
- 🧪 The good ones built in: item physics, keystrokes, armor and potion HUD, zoom, chat heads, hit color and more
- ❌ Anything servers ban: freelook, auto-GG, click helpers that Pika does not allow (off or left out)

## 9. Finish
- ⬜ Tests for all new code
- ⬜ README, help text, notes
- ⬜ Merge to `main`, new program in `bin/`

Last update: 1 January 2027
