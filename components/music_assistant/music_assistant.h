#pragma once
#include "esphome/core/component.h"
#include "esphome/components/smart_display/plugin_api.h"

namespace esphome::music_assistant {

// A text of Home Assistant reaches the screen in at most 48 bytes; an entity id comes whole, in a tile's options.
constexpr int TEXT = 52, ENTITY = 96;
// The players the list of speakers takes at most.
constexpr int MOST_PLAYERS = 24;

struct Player {
  enum State : uint8_t { GONE, OFF, IDLE, PAUSED, PLAYING };
  char entity[ENTITY] = {}, name[TEXT] = {}, title[TEXT] = {}, artist[TEXT] = {};
  State state = GONE;
  bool ours = false;            // a player of Music Assistant (mass_player_type), not the speaker's own integration's
  bool band = false;            // a group Music Assistant keeps as a player: its volume is the whole group's
  bool muted = false, shuffle = false;
  char repeat = 'o';            // 'o' off, 'a' all, '1' one
  bool guess = false;           // from the list of players, and Home Assistant has not said how it is yet
  char lead[TEXT] = {};         // the first of the players it plays together with: the same for all of them
  bool several = false;         // that group has a second player: one that plays alone may name itself as its group
  bool joined = false;          // what a finger last asked: to play along with the tile's player, or no longer,
  uint32_t joined_at = 0;       // and when; 0: nothing, or Home Assistant says the same by now
  int volume = -1;              // percent, -1 for a player that says none
  int balance = -1;             // its volume when the group's was first moved, -1 when there is none to keep
  int32_t duration = 0, position = 0;
  uint32_t position_at = 0, features = 0;
  uint32_t touched = 0;         // when a finger last changed it: Home Assistant's history is seconds behind that
  // Seconds into the track at `epoch`.
  int32_t at(uint32_t epoch) const;
  bool with(const Player &other) const;   // whether the two play together
  // What Home Assistant's history says of it (the manifest's answer to history/history_during_period).
  void read(JsonObjectConst answer);
};

// An id of Home Assistant in a list: an entity's, a device's.
struct Id {
  char text[TEXT] = {};
};

// The tile's own player, the other one a person switched to on the screen, and which of the two the tile works on. The
// tile's cards read it too, and it outlives the tile object, which a board without PSRAM makes again every time its page
// comes back.
struct Shelf : tessera::InPsram {
  int tile = -1;
  int count = 0, active = 0;    // `active` 0: the tile's own, whose state the app sends; 1: the other, which is asked for
  Player players[2];
  uint32_t polled = 0;          // when the other one was last asked for
  tessera::List<Id> mates;      // the players the tile's own plays together with, itself among them
  char button[ENTITY] = {};     // Music Assistant's "Favorite current song" of the tile's own player
  char order[24] = {};          // the order of the library

  void set(const tessera::TileContext &c);
  void set(const char *entity);   // no options: a card that no tile of this plugin opened
  void read(JsonObjectConst data);
  void choose(const Player &p);   // the tile works on this player from now on
  bool mate(const char *entity) const;
  bool grouped() const;           // whether the player the tile works on plays together with another
  bool beside() const;            // whether that is the tile's own player, or one that plays together with it
  Player *now() { return active < count ? &players[active] : nullptr; }
};

// An item of the library.
struct Item {
  char name[TEXT] = {}, uri[TEXT] = {}, artist[TEXT] = {};
};

// How an item is played.
enum class How : uint8_t { NOW, NEXT, ADD, RADIO };

// Who waits for an answer of the app: a card with a list, while it is open.
class Listener {
 public:
  virtual void on_answer(JsonObjectConst message) = 0;
};

class MusicAssistant : public Component, public tessera::Plugin {
 public:
  void setup() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void on_message(JsonObjectConst message) override {
    if (following_ && (message["re"] | 0u) == following_) return followed(message);
    if (listener) listener->on_answer(message);
  }

  Shelf *shelf(int tile);
  Shelf *shelf(const tessera::CardContext &c);
  // Play `item` of `kind` (Music Assistant's media type) on a player. False when it was not sent.
  bool play(const Player &player, const Item &item, const char *kind, How how);
  void open(const char *card, const Shelf &shelf, bool from_player, bool volumes = false);
  // Ask how a player is; 0 when it was not sent.
  uint32_t ask_state(const char *entity);
  void heard(JsonObjectConst answer);   // to that question, before it is read
  // Ask for the id of the integration, and take it from the answer: false when there is none.
  uint32_t ask_entry();
  bool take_entry(JsonObjectConst message);
  // Once a second from what is on the glass: keeps a player that is not the tile's own up to date.
  void follow(Shelf *shelf);

  Listener *listener = nullptr;
  char entry[TEXT] = {};        // the id of Home Assistant's Music Assistant integration, once asked
  tessera::List<Id> roster;     // the entities of Music Assistant's players, once asked
  uint32_t roster_at = 0;       // when
  bool from_player = false;     // the open card was opened from the player's: Back goes there
  bool volumes = false;         // the speakers' card shows how loud the group is
  // What the library remembers while the screen runs: the kind shown last and the favourites filter.
  int kind = 0;
  bool favorites = false;
  // The item whose actions the popup shows.
  Item picked;
  int picked_kind = 0;
  Player picked_player;

 private:
  void followed(JsonObjectConst message);

  // The card to open once the tap is over.
  struct { const char *card = nullptr; const Shelf *shelf = nullptr; bool from = false, volumes = false; } opening_;
  // How many seconds ago the moment is that a player's state is asked for: the shorter, the sooner a change shows.
  int behind_ = 1;
  uint32_t following_ = 0, followed_at_ = 0;   // the question about the other player of `followed_` that is on its way
  bool follows_queue_ = false;                 // it asks for the place in the track
  Shelf *followed_ = nullptr;
  char followed_entity_[ENTITY] = {};
  tessera::List<Shelf *> shelves_;   // one per player tile, never freed: tiles and cards point to them
};

}  // namespace esphome::music_assistant
