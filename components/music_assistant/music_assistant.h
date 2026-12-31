#pragma once
#include "esphome/core/component.h"
#include "esphome/components/smart_display/plugin_api.h"

namespace esphome::music_assistant {

// A text of Home Assistant reaches the screen in at most 48 bytes; an entity id comes whole, in a tile's options.
constexpr int TEXT = 52, ENTITY = 96;
// The tile's own player and the options player_2 to player_5.
constexpr int PLAYERS = 5;

struct Player {
  enum State : uint8_t { GONE, OFF, IDLE, PAUSED, PLAYING };
  char entity[ENTITY] = {}, name[TEXT] = {}, title[TEXT] = {}, artist[TEXT] = {};
  State state = GONE;
  bool ours = false;            // a player of Music Assistant (mass_player_type), not the speaker's own integration's
  bool muted = false, shuffle = false;
  char repeat = 'o';            // 'o' off, 'a' all, '1' one
  uint8_t group = 0;            // the players of this tile it plays together with, a bit each
  int volume = -1;              // percent, -1 for a player that says none
  int32_t duration = 0, position = 0;
  uint32_t position_at = 0, features = 0;
  // Seconds into the track at `epoch`.
  int32_t at(uint32_t epoch) const;
};

// The players of one tile and which of them it works on. The tile's cards read it too, and it outlives the tile object,
// which a board without PSRAM makes again every time its page comes back.
struct Shelf : tessera::InPsram {
  int tile = -1;
  int count = 0, active = 0;
  int8_t slot[PLAYERS] = {-1, -1, -1, -1, -1};   // where the tile's own entity and each option stand in `players`
  Player players[PLAYERS];
  char button[ENTITY] = {};     // Music Assistant's "Favorite current song" of the tile's own player
  char order[24] = {};          // the order of the library

  void set(const tessera::TileContext &c);
  void set(const char *entity);   // one player and no options: a card that no tile of this plugin opened
  void read(JsonObjectConst data);
  const Player *now() const { return active < count ? &players[active] : nullptr; }
};

// An item of the library.
struct Item {
  char name[TEXT] = {}, uri[TEXT] = {}, artist[TEXT] = {};
};

// How an item is played.
enum class How : uint8_t { NOW, NEXT, ADD, RADIO };

// Who waits for an answer of the app: the library's or the queue's card, while it is open.
class Listener {
 public:
  virtual void on_answer(JsonObjectConst message) = 0;
};

class MusicAssistant : public Component, public tessera::Plugin {
 public:
  void setup() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void on_message(JsonObjectConst message) override {
    if (listener) listener->on_answer(message);
  }

  Shelf *shelf(int tile);
  Shelf *shelf(const tessera::CardContext &c);
  // Play `item` of `kind` (Music Assistant's media type) on a player. False when it was not sent.
  bool play(const Player &player, const Item &item, const char *kind, How how);
  void open(const char *card, const Shelf &shelf, bool from_player);

  Listener *listener = nullptr;
  char entry[TEXT] = {};        // the id of Home Assistant's Music Assistant integration, once asked
  bool from_player = false;     // the open card was opened from the player's: Back goes there
  // What the library remembers while the screen runs: the kind shown last and the favourites filter.
  int kind = 0;
  bool favorites = false;
  // The item whose actions the popup shows.
  Item picked;
  int picked_kind = 0;
  Player picked_player;

 private:
  tessera::List<Shelf *> shelves_;   // one per player tile, never freed: tiles and cards point to them
};

}  // namespace esphome::music_assistant
