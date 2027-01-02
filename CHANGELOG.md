# Changelog

## 0.3.1
- Fixed: the key that groups a speaker, and takes it out of the group again, was grey and did nothing. Home Assistant's
  history does not say what a player can do, and the plugin took that for a player that can do nothing. The keys and the
  volume of a player you switched to, and the volumes of the speakers in a group, work again for the same reason.
- Fixed: a tap on the volume of the player's card opens the volumes of the whole group and of each speaker in it. It set
  the volume of the one player instead. A player that plays alone is set there directly, as before.
- A speaker joins the group's first player, also when the tile's own player only follows along.
- The volumes of a group are there sooner: they no longer wait for the list of all players.
- The cover stays when you switch to a speaker that plays together with the tile's own player.

## 0.3.0
- **Volume of a group**: the volume key in the top bar of **Speakers** shows the whole group and each speaker in it, to
  drag or to step. The group keeps the balance between its speakers. A tap on the level of the tile opens it.
- Speakers that play together come first in the list.
- The plugin can be drawn in Tessera's editor, with what your player plays.

## 0.2.0
- **Speakers** lists every player of Music Assistant by itself, as its own app does: nothing to choose in the editor
  beforehand, and a new player is there the next time the list is asked for. The options under **More players** are gone.
- The plugin asks for two more rights: which entities the integration has, and how a player is.
- Fixed: a screen could restart when it turned light or dark after the library or the queue had been opened from the tile.

## 0.1.1
- **More players** lists Music Assistant's players, no longer every speaker of Home Assistant. The key under the list
  shows all media players when you want them.

## 0.1.0
- First version: a player for your Music Assistant speakers, with the library, the favourites, the queue and moving or
  grouping the music between speakers.
