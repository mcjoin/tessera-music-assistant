# Music Assistant

> Needs Home Assistant's **Music Assistant** integration, and Tessera 0.40 of the plugin API or newer (update the app and the screen first).

A player for your Music Assistant speakers with your own library on the screen: playlists, albums, artists, tracks, radio
stations, podcasts and audiobooks, all of them or your favorites alone. The library is read from Music Assistant each time
you open it, so there is nothing to copy into the editor.

## Set up

1. In Home Assistant, add the **Music Assistant** integration (Settings, Devices & services) if you have not.
2. Check that your speakers are there as entities of that integration. A speaker that is missing is switched off for Home
   Assistant: in Music Assistant, open Settings, Players, the player, and turn on that it is exposed to Home Assistant.
3. Add this plugin to a screen in Tessera. The screen builds once.
4. In Layout, place the **Music Assistant player** tile from the library's Plugins group and choose its player. The list
   has Music Assistant's players only.
5. Optional: under **Favorite button**, choose the button "Favorite current song" of the same player. The tile gets a heart.

## What it does

- **The tile** shows the cover, the title, the artist and the time, with previous, play and next, shuffle, repeat, the
  heart and the volume, as many as fit its size. A tap beside the keys opens the player over the whole screen, where a
  finger drags the volume and the place in the track.
- **Library**: a key per kind on top, a heart in the top bar for the favorites alone. A tap on an item plays it. The key
  with the dots offers play now, play next, add to queue, and play similar music.
- **Queue**: what plays and what comes next.
- **Speakers**: every player of Music Assistant, with nothing to set up. A tap switches the tile to a player, the first
  key moves the music there, the second one groups it.
- **Volume of a group**: where speakers play together, the volume key in the top bar of **Speakers** shows the whole
  group first and then each speaker. Drag a level or press its keys. A tap on the level of the tile or of the player's
  card goes there too; a player that plays alone is set on its card directly. The
  group moves every speaker by the same share, so how loud they are beside each other stays as you set it.

## Good to know

- Rows of the library show an icon, not a cover: Music Assistant gives its pictures at an address inside your home, and
  Tessera fetches pictures for a plugin from public hosts only.
- The tile keeps the player you chose in the editor as its own, and hears of it at once. Another player you switch to on
  the screen is asked for every five seconds, and Home Assistant's history, where its state comes from, is a few seconds
  behind: a new title shows that much later. What you press shows at once.
- A player you left out of Home Assistant's recorder is in the list without its state.
- The list holds 24 players. A player whose entity id is 48 characters or longer is not in it.
- A group is as loud as its loudest speaker, as in Music Assistant. For speakers you put together yourself, Home
  Assistant has no volume of the group, so the screen sets each of them: they follow one after the other.
- The volume on the tile and on the player's card is the chosen player's own.
- The editor shows the tile as it is on the screen when Tessera has this plugin built for it: for plugins of its
  community list, and for a folder with a `.preview`. Added with a link, the editor shows a plain card in its place. The
  screen itself is the same either way.
- The cover is shown for the tile's own player and for a speaker that plays together with it. Tessera gives a plugin no
  cover of another one.
- The queue is to read. Home Assistant 2026.12 has no action that jumps to an item.
- With more than one Music Assistant server in Home Assistant, the library is the first one's that runs.
- The plugin asks Home Assistant for its list of Music Assistant integrations, because the library action wants the
  integration's id, and for the entities of that integration. It talks to nothing outside Home Assistant.

Not an official Music Assistant product.
