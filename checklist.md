# SlipperSteve2: the big picture

A Minecraft 1.8.9 client made for PvP on a weak laptop (Intel N5000).

✅ done and tested on my test server · 🧪 written, needs your eyes or a real server · ⬜ not started · ❌ decided against

## 1. Foundation
- ✅ Joins 1.8.9 servers, loads the world, moves like vanilla (0 setbacks in the walking test)
- ✅ Combat, mining, placing, eating, blocking, bow, inventory clicks
- ✅ Own renderer with resource packs, Faithful 64x
- ✅ Every build is made and tested by GitHub, never on your laptop
- ⬜ **A long session on a real server.** Everything so far ran against my test server.

## 2. FPS
- ✅ Measured in a real window at 1366x768: 119 FPS with 60 players around you (old build 120, last build 77-102), 113 FPS on the big map (old build 106), 131 FPS there with Graphics: Fastest
- ✅ Your own settings (ultra, shadows, bloom, PBR, smooth edges, sharpening): 82-87 FPS on the big map for 38 seconds in a row (was 43), 82 with 60 players around you (was 46)
- ✅ Adaptive resolution: 70-100 % of the pixels, just enough for your 77 Hz monitor. At full resolution it is 69 FPS
- ⚠️ The laptop shares one small power budget: a single busy program next to the game costs about 14 of those 63 FPS
- ✅ Chunks, players and blocks you cannot see are skipped
- ✅ The 3D skins had cost about 20 FPS in crowds (my earlier "costs nothing" was wrong, I had only measured without a window). They are cheap now.
- ⬜ More speed: cheaper shadows, far players animated less often

## 3. Looks
- ✅ Shadows, water, clouds, sky, connected grass, 3D logs
- ✅ Item models in the hand and on the ground, block damage, fire, skins and capes
- ✅ Ice and glass fixed
- ✅ Real Minecraft particles, bubbles that face you, no black squares around them
- ✅ Text on signs, maps, player heads, paintings, XP orbs
- ✅ Motion blur, blur behind menus, saturation, brightness, block outlines
- ✅ Lightning
- ✅ View bobbing is smooth and no longer shakes the sky
- ✅ Ice next to water no longer shows a waterfall inside
- ✅ Rounder tree trunks with sharp bark, thick trunks too, no more holes at the corners
- ✅ Connected glass and panes: one frame around the whole window
- ✅ Smooth terrain: real slopes in grass, earth and sand (you still walk on the normal blocks)
- ✅ Big pictures made of map frames
- ✅ Broken blocks fall apart into pieces that bounce and roll
- ✅ Stronger pale colors (vibrance) at no cost
- 🧪 Horses
- ✅ Warmer sun and richer water, in the direction of Complementary and BSL

## 4. Players and animations
- ✅ 1.7 animations, Fresh Moves
- ✅ Jumping, landing, leaning, bending knees and elbows
- ✅ Cloth capes, 3D skin layers
- ✅ Hurt cam to the side you were hit on, own hit color
- ✅ Health of other players as small hearts (or a number), with golden hearts and bigger health bars. A health scoreboard of the server is used when there is one, and made up values are hidden
- ✅ Names turn red on a hit
- 🧪 Mo' Bends style moves for every situation: walking, running, backward, sneaking, jumping, falling, swimming, climbing, riding, sleeping, dying, sword combos, fists, bow, eating
- ✅ Your own model no longer shakes in F5
- ✅ "See own body": chest, arms, legs and armor when you look down, and a shadow with a head
- ✅ Hands no longer show the color of the sleeve
- ✅ Hold the middle mouse button to look around

## 5. Screens and HUD
- ✅ Hotbar, hearts, food, scoreboard, player list, boss bar, titles
- ✅ Menus: pause, settings, key binds, server list, HUD editor, death, signs
- ✅ Chat with colors, links, heads and history
- ✅ Chests and shops that look like the resource pack
- ✅ Real-time clock, day and night that follow your clock
- ✅ **Maximum real screen estate (F10)**: everything hides until it matters
- ✅ **Hide fire**, next to low fire
- ✅ Main menu: start the game without any flags, everything is saved
- ✅ Menus, lists and the HUD open smoothly, items glide between slots
- ✅ Saturation and food values (like AppleSkin), time bars on potion effects
- 🧪 Hit marks, damage numbers and a red arc on the side you were hit from
- ✅ Arrow path before you shoot or throw
- ✅ Automatic /login and /register with a password per server
- ✅ Auto jump and walking with the inventory open (both off until you switch them on)

## 6. Sound
- ✅ Vanilla sounds, no echo, volume 30
- 🧪 Server sounds (they were never played before)

## 7. BedWars
- ✅ Compass needle points at its target
- ✅ Shop window with all its items
- ✅ Fireballs, pearls, bridge eggs, milk, potions and blocks are used the right way
- ✅ Chest lids open and close
- 🧪 A whole BedWars round on a real server

## 8. Mods
- ✅ All mods of your packs, Lunar, CraftRise and SonOyuncu read and sorted
- ✅ The good ones built in: item physics, keystrokes, armor and potion HUD, zoom, chat heads, hit color and more
- ❌ Auto-GG and click helpers that Pika does not allow (off or left out)
- ⚠️ Looking around and the arrow path switch themselves off on Hypixel, which bans them
- ⬜ Skies of resource packs

## 9. Finish
- ✅ Tests for the new code
- ✅ README, help text, notes
- ✅ Merged to `main`, new program in `bin/`

Last update: 1 January 2027
