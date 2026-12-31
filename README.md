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

## Good to know

- Rows of the library show an icon, not a cover: Music Assistant gives its pictures at an address inside your home, and
  Tessera fetches pictures for a plugin from public hosts only.
- The tile keeps the player you chose in the editor as its own, and hears of it at once. Another player you switch to on
  the screen is asked for every five seconds, and Home Assistant's history, where its state comes from, is a few seconds
  behind: a new title shows that much later. What you press shows at once.
- A player you left out of Home Assistant's recorder is in the list without its state.
- The list holds 24 players. A player whose entity id is 48 characters or longer is not in it.
- The cover is shown for the tile's own player. Tessera gives a plugin no cover of another one.
- The queue is to read. Home Assistant 2026.12 has no action that jumps to an item.
- With more than one Music Assistant server in Home Assistant, the library is the first one's that runs.
- The plugin asks Home Assistant for its list of Music Assistant integrations, because the library action wants the
  integration's id, and for the entities of that integration. It talks to nothing outside Home Assistant.

Not an official Music Assistant product.
