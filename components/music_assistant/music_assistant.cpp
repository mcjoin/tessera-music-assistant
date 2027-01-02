#include "music_assistant.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

namespace esphome::music_assistant {

using tessera::Font;
using tessera::Hue;
using tessera::Tone;
namespace ui = tessera::ui;

// Icons of Tessera's set.
constexpr uint32_t ICON_PLAY = 0xF040A, ICON_PAUSE = 0xF03E4, ICON_NEXT = 0xF04AD, ICON_PREVIOUS = 0xF04AE;
constexpr uint32_t ICON_SHUFFLE = 0xF049F, ICON_REPEAT = 0xF0456, ICON_REPEAT_ONE = 0xF0458, ICON_HEART = 0xF02D1;
constexpr uint32_t ICON_QUIETER = 0xF075E, ICON_LOUDER = 0xF075D, ICON_MUTED = 0xF0581, ICON_CHECK = 0xF012C;
constexpr uint32_t ICON_LIBRARY = 0xF0CB8, ICON_QUEUE = 0xF0279, ICON_SPEAKERS = 0xF0D38, ICON_SPEAKER = 0xF04C3;
constexpr uint32_t ICON_MUSIC = 0xF075A, ICON_MORE = 0xF01D8, ICON_PLUS = 0xF0415, ICON_MOVE = 0xF0118;
constexpr uint32_t ICON_VOLUME = 0xF057E;
constexpr uint32_t ICON_PLAY_NEXT = 0xF0411, ICON_RADIO = 0xF0439;

// What a player can do (Home Assistant's MediaPlayerEntityFeature).
constexpr uint32_t CAN_SEEK = 2, CAN_VOLUME = 4, CAN_PREVIOUS = 16, CAN_NEXT = 32, CAN_SHUFFLE = 32768,
                   CAN_REPEAT = 262144, CAN_GROUP = 524288;
// Home Assistant's history never holds `supported_features` (ALL_DOMAIN_EXCLUDE_ATTRS of its recorder), so of a player read
// from there it is not known what it can do. Every player of Music Assistant has the keys; one without a volume says none,
// and one that cannot be grouped is refused by Music Assistant.
constexpr uint32_t CAN_ALL = CAN_SEEK | CAN_VOLUME | CAN_PREVIOUS | CAN_NEXT | CAN_SHUFFLE | CAN_REPEAT | CAN_GROUP;

// The kinds of the library, by Music Assistant's media types.
struct Kind {
  const char *type;
  uint32_t icon;
  bool radio;   // "Play similar music" works from it
};
constexpr Kind KINDS[] = {{"playlist", 0xF0CB8, true}, {"album", 0xF0025, true},    {"artist", 0xF0803, true},
                          {"track", 0xF0387, true},    {"radio", 0xF0439, false},   {"podcast", 0xF0994, false},
                          {"audiobook", 0xF02CB, false}};
constexpr int KIND_COUNT = sizeof(KINDS) / sizeof(KINDS[0]);

constexpr uint32_t ANSWER_MS = 12000;   // how long an answer may take
constexpr uint32_t SAID_MS = 4000;      // how long "Starting" stays
constexpr uint32_t FOLLOW_MS = 5000;    // how often a player that is not the tile's own is asked for
constexpr uint32_t TOUCHED_MS = 10000;   // Home Assistant writes its history every five seconds: a finger's change stays so long
constexpr uint32_t ROSTER_MS = 600000;  // how long the list of players is good for
constexpr size_t WHOLE = 48;            // a text of an answer as long as this may have been cut

// A text that does not fit ends before the letter that would be cut in two.
template <size_t N> static void copy(char (&to)[N], const char *from) {
  if (!from) from = "";
  size_t n = strlen(from);
  if (n >= N)
    for (n = N - 1; n && (from[n] & 0xC0) == 0x80;) --n;
  memmove(to, from, n);
  to[n] = 0;
}

// ---- the players ----

int32_t Player::at(uint32_t epoch) const {
  int32_t s = position;
  if (state == PLAYING && position_at && epoch > position_at) s += static_cast<int32_t>(epoch - position_at);
  return std::max<int32_t>(0, duration > 0 ? std::min(s, duration) : s);
}

void Shelf::set(const tessera::TileContext &c) {
  // The player a person switched to stays while the tile keeps its own.
  const char *own = c.entity ? c.entity : "";
  if (!count || strcmp(players[0].entity, own)) {
    count = 0;
    set(own);
  }
  copy(button, c.options["favorite"] | "");
  copy(order, c.options["order"] | "sort_name");
}

void Shelf::set(const char *entity) {
  if (count && !strcmp(players[0].entity, entity)) return;
  count = *entity ? 1 : 0;
  active = 0;
  players[0] = Player();
  copy(players[0].entity, entity);
  mates.clear();
}

bool Shelf::mate(const char *entity) const {
  for (const Id &id : mates)
    if (!strncmp(id.text, entity, 44)) return true;
  return false;
}

bool Shelf::grouped() const {
  if (active >= count) return false;
  const Player &p = players[active];
  return p.band || (beside() ? mates.size() > 1 : p.several);
}

bool Shelf::beside() const { return active < count && (active == 0 || mate(players[active].entity)); }

void Shelf::choose(const Player &p) {
  if (count && !strcmp(players[0].entity, p.entity)) {
    active = 0;
    return;
  }
  if (!count) return;
  players[1] = p;
  count = 2;
  active = 1;
  polled = 0;
}

static Player::State state_of(const char *word) {
  if (!strcmp(word, "playing") || !strcmp(word, "buffering")) return Player::PLAYING;
  if (!strcmp(word, "paused")) return Player::PAUSED;
  if (!strcmp(word, "off") || !strcmp(word, "standby")) return Player::OFF;
  if (!*word || !strcmp(word, "unavailable") || !strcmp(word, "unknown")) return Player::GONE;
  return Player::IDLE;
}

static char repeat_of(const char *word) { return !strcmp(word, "all") ? 'a' : !strcmp(word, "one") ? '1' : 'o'; }

void Shelf::read(JsonObjectConst data) {
  if (!count || data["state"].isNull()) return;
  Player &p = players[0];
  JsonObjectConst a = data["attributes"];
  p.state = state_of(data["state"] | "");
  copy(p.name, data["name"] | p.entity);
  copy(p.title, a["media_title"] | "");
  copy(p.artist, a["media_artist"] | "");
  p.duration = static_cast<int32_t>(a["media_duration"] | 0.0f);
  p.position = static_cast<int32_t>(a["media_position"] | 0.0f);
  p.position_at = a["media_position_updated_at"] | 0u;
  p.volume = a["volume_level"].isNull() ? -1 : static_cast<int>(lroundf((a["volume_level"] | 0.0f) * 100));
  p.muted = a["is_volume_muted"] | false;
  p.shuffle = a["shuffle"] | false;
  p.repeat = repeat_of(a["repeat"] | "off");
  p.features = a["supported_features"] | 0u;
  p.ours = !a["mass_player_type"].isNull();
  p.band = !strcmp(a["mass_player_type"] | "", "group");
  copy(p.lead, a["group_members"][0] | "");
  mates.clear();
  for (JsonVariantConst id : a["group_members"].as<JsonArrayConst>()) {
    if (static_cast<int>(mates.size()) >= MOST_PLAYERS) break;
    mates.push_back(Id());
    copy(mates.back().text, id | "");
  }
}

void Player::read(JsonObjectConst r) {
  // Nothing: a player that Home Assistant's history leaves out. A finger's change is newer than the history for a while.
  if (r["state"].isNull() || (touched && esphome::millis() - touched < TOUCHED_MS)) return;
  touched = 0;
  guess = false;
  state = state_of(r["state"] | "");
  if (!r["name"].isNull()) copy(name, r["name"] | "");
  const char *track = r["title"] | "";
  if (strcmp(title, track)) position = 0, position_at = 0;
  copy(title, track);
  copy(artist, r["artist"] | "");
  duration = static_cast<int32_t>(r["duration"] | 0.0f);
  volume = r["volume"].isNull() ? -1 : static_cast<int>(lroundf((r["volume"] | 0.0f) * 100));
  muted = (r["muted"] | 0) != 0;
  shuffle = (r["shuffle"] | 0) != 0;
  repeat = repeat_of(r["repeat"] | "off");
  features = CAN_ALL;
  // A player that is away has no attributes of its own, so only one that is there can be somebody else's.
  ours = state == GONE || !r["type"].isNull();
  band = !strcmp(r["type"] | "", "group");
  copy(lead, r["lead"] | "");
  several = !r["second"].isNull();
}

bool Player::with(const Player &other) const {
  // An id longer than a text may be comes cut: its start tells the players of a home apart.
  return lead[0] && strcmp(entity, other.entity) && (!strncmp(lead, other.lead, 44) || !strncmp(lead, other.entity, 44));
}

// ---- asking for players ----

uint32_t MusicAssistant::ask_state(const char *entity) {
  const time_t since = static_cast<time_t>(tessera::epoch()) - behind_;
  if (since < 1000000) return 0;
  struct tm t;
  gmtime_r(&since, &t);
  char when[32];
  strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%S+00:00", &t);
  JsonDocument d;
  d["ask"] = "history/history_during_period";
  d["data"]["start_time"] = when;
  d["data"]["entity_ids"].to<JsonArray>().add(entity);
  d["data"]["significant_changes_only"] = false;
  return tessera::send(this, d.as<JsonObjectConst>());
}

void MusicAssistant::heard(JsonObjectConst r) {
  // Nothing at all: the moment asked for may not have come yet on Home Assistant's clock.
  if (r["state"].isNull()) behind_ = 5;
}

uint32_t MusicAssistant::ask_entry() {
  JsonDocument d;
  d["ask"] = "config_entries/get";
  d["data"]["domain"] = "music_assistant";
  return tessera::send(this, d.as<JsonObjectConst>());
}

bool MusicAssistant::take_entry(JsonObjectConst m) {
  // Of several servers the first one that runs.
  const char *found = "";
  for (JsonObjectConst e : m["result"].as<JsonArrayConst>()) {
    const bool runs = !strcmp(e["state"] | "", "loaded");
    if (runs || !*found) found = e["entry_id"] | "";
    if (runs) break;
  }
  copy(entry, found);
  return entry[0];
}

void MusicAssistant::follow(Shelf *s) {
  const uint32_t now = esphome::millis();
  if (following_ && now - followed_at_ < ANSWER_MS) return;
  following_ = 0;
  if (s->active != 1 || s->count < 2 || (s->polled && now - s->polled < FOLLOW_MS)) return;
  s->polled = std::max<uint32_t>(1, now);
  followed_ = s;
  followed_at_ = now;
  follows_queue_ = false;
  copy(followed_entity_, s->players[1].entity);
  following_ = ask_state(followed_entity_);
}

void MusicAssistant::followed(JsonObjectConst m) {
  following_ = 0;
  Player &p = followed_->players[1];
  if (!(m["ok"] | false) || followed_->count < 2 || strcmp(p.entity, followed_entity_)) return;
  JsonObjectConst r = m["result"];
  if (follows_queue_) {
    if (r["elapsed"].isNull()) return;
    p.position = static_cast<int32_t>(r["elapsed"] | 0.0f);
    p.position_at = tessera::epoch();
    return;
  }
  heard(r);
  p.read(r);
  if (p.state < Player::PAUSED || p.duration <= 0) return;
  // The history has no place in the track; the queue has.
  JsonDocument d;
  d["ask"] = "call_service:music_assistant.get_queue";
  d["data"]["entity_id"] = p.entity;
  follows_queue_ = true;
  followed_at_ = esphome::millis();
  following_ = tessera::send(this, d.as<JsonObjectConst>());
}

Shelf *MusicAssistant::shelf(const tessera::CardContext &c) {
  Shelf *s = shelf(c.tile);
  // Opened by a tap action and not by a tile of this plugin: the card has the one player it was opened for.
  if (c.tile < 0 || !s->count) s->set(c.entity ? c.entity : "");
  return s;
}

Shelf *MusicAssistant::shelf(int tile) {
  for (Shelf *s : shelves_)
    if (s->tile == tile) return s;
  Shelf *s = new Shelf();
  s->tile = tile;
  shelves_.push_back(s);
  return s;
}

bool MusicAssistant::play(const Player &player, const Item &item, const char *kind, How how) {
  JsonDocument d;
  // The app cuts a text at 48 bytes, and a cut address names nothing: Music Assistant finds the item by its name then.
  const bool whole = item.uri[0] && strlen(item.uri) < 46;
  d["media_id"] = whole ? item.uri : item.name;
  d["media_type"] = kind;
  if (!whole && item.artist[0]) d["artist"] = item.artist;
  d["enqueue"] = how == How::NEXT ? "next" : how == How::ADD ? "add" : "replace";
  if (how == How::RADIO) d["radio_mode"] = true;
  return tessera::action("music_assistant.play_media", player.entity, d.as<JsonVariantConst>());
}

void MusicAssistant::open(const char *card, const Shelf &shelf, bool from, bool loud) {
  // Not from within the tap: Tessera takes the pager a card makes while a tile is called for the tile's own, and paints it
  // when the look changes, with the card and its pager long gone. LVGL calls back after the tap, on a screen and in the
  // editor's preview, which has no loop of ESPHome. A shelf is never freed, so it is there then.
  const bool waits = opening_.card;
  opening_.card = card;
  opening_.shelf = &shelf;
  opening_.from = from;
  opening_.volumes = loud;
  if (waits) return;
  lv_async_call(
      [](void *plugin) {
        auto *me = static_cast<MusicAssistant *>(plugin);
        const auto o = me->opening_;
        me->opening_.card = nullptr;
        me->from_player = o.from;
        me->volumes = o.volumes;
        tessera::open_card(me->plugin_id(), o.card, o.shelf->count ? o.shelf->players[0].entity : "", o.shelf->tile,
                           me->text(o.card));
      },
      this);
}

// ---- parts ----

// A key: a rounded block a finger presses, with an icon, a word or both in its middle. It keeps its own place: LVGL says
// 0 until it lays out.
struct Key {
  lv_obj_t *block = nullptr, *icon = nullptr, *word = nullptr;
  int x = 0, y = 0, w = 0, h = 0;
  theme::Role fill = theme::TRACK;
  bool lit = false, able = true;

  void make(lv_obj_t *parent, int x_, int y_, int w_, int h_, uint32_t glyph, Font face = Font::ICON) {
    x = x_, y = y_, w = w_, h = h_;
    block = ui::block(parent, theme::TRACK);
    lv_obj_remove_flag(block, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(block, 0, 0);
    lv_obj_set_size(block, w, h);
    lv_obj_set_pos(block, x, y);
    ui::takes_taps(block);
    icon = ui::label(block, face, theme::INK);
    lv_obj_set_width(icon, w);
    lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(icon, 0, (h - ui::line_height(face)) / 2);
    ui::set_text(icon, ui::icon(glyph));
  }
  // A word beside the icon, the two in the middle; none where they do not fit.
  void say(const std::string &text, Font face = Font::BODY) {
    const int iw = ui::line_height(Font::ICON_SMALL), gap = ui::px(6), tw = ui::text_width(text, face) + 2;
    if (iw + gap + tw + ui::px(12) > w) return;
    ui::set_font(icon, Font::ICON_SMALL);
    const int left = (w - iw - gap - tw) / 2;
    lv_obj_set_width(icon, iw);
    lv_obj_set_pos(icon, left, (h - ui::line_height(Font::ICON_SMALL)) / 2);
    word = ui::label(block, face, theme::INK);
    lv_obj_set_width(word, tw);
    lv_obj_set_pos(word, left + iw + gap, (h - ui::line_height(face)) / 2);
    ui::set_text(word, text);
  }
  void glyph(uint32_t code) const { ui::set_text(icon, ui::icon(code)); }
  void paint() const {
    if (!block) return;
    ui::set_fill(block, Tone::NORMAL, lit ? theme::ACCENT : fill);
    const theme::Role ink = lit ? theme::ON_ACCENT : able ? theme::INK : theme::MUTED;
    ui::set_color(icon, ink);
    if (word) ui::set_color(word, ink);
  }
  void set(bool on, bool can = true) {
    lit = on, able = can;
    paint();
  }
  bool hit(tessera::Point p) const {
    const int s = ui::px(3);
    return block && p.x >= x - s && p.x < x + w + s && p.y >= y - s && p.y < y + h + s;
  }
};

static std::string clock_of(int32_t s) {
  char t[16];
  if (s >= 3600)
    snprintf(t, sizeof(t), "%d:%02d:%02d", static_cast<int>(s / 3600), static_cast<int>(s / 60 % 60), static_cast<int>(s % 60));
  else
    snprintf(t, sizeof(t), "%d:%02d", static_cast<int>(s / 60), static_cast<int>(s % 60));
  return t;
}

// ---- the player's face, on the tile and on its card ----

enum Act : uint8_t { PREVIOUS, PLAY, NEXT, SHUFFLE, REPEAT, HEART, QUIETER, LOUDER, LIBRARY, QUEUE, SPEAKERS, ACTS };

class Face {
 public:
  Face(MusicAssistant *plugin) : plugin_(plugin) {}

  // Lay the face out in `parent`, w x h from `x0`, `y0`. `card`: on the player's own card, where a finger may drag the
  // volume and the place in the track. False when the ways to the library, the queue and the speakers found no room.
  bool make(Shelf *shelf, lv_obj_t *parent, int x0, int y0, int w, int h, bool card) {
    shelf_ = shelf;
    card_ = card;
    // A large face is read from across the room.
    if (h >= ui::mm(60) && w >= ui::mm(100)) small_ = Font::BODY_LARGE;
    const int gap = ui::px(8);
    const int th = ui::line_height(Font::TITLE), bh = ui::line_height(Font::BODY);
    const int key = std::clamp(h * 13 / 100, ui::mm(9), ui::mm(14));
    if (h < th + bh + gap + key) {
      low(parent, x0, y0, w, h);
      return false;
    }
    int rest = h;
    // From the foot up: the ways to the cards (a tile), the volume, the keys. Each only where the words keep their room.
    const int words = std::max(th + bh, ui::mm(11));
    // On the card they come after the volume: a low card has them in its top bar.
    const bool ways = card ? rest - 3 * (key + gap) >= ui::mm(22) : rest - 2 * (key + gap) >= words;
    if (ways) {
      rest -= key + gap;
      row(parent, x0, y0 + rest + gap, w, key, {LIBRARY, QUEUE, SPEAKERS}, true);
    }
    const bool volume = rest - 2 * (key + gap) >= ui::mm(card ? 14 : 18);
    if (volume) {
      rest -= key + gap;
      volume_row(parent, x0, y0 + rest + gap, w, key);
    }
    rest -= key + gap;
    controls(parent, x0, y0 + rest + gap, w, key, volume);
    info(parent, x0, y0, w, rest, h >= ui::mm(60));
    return ways;
  }

  void paint(uint32_t epoch) {
    const Player *p = shelf_ ? shelf_->now() : nullptr;
    std::string title, line, name = p ? p->name : "";
    const bool media = p && p->state >= Player::PAUSED && p->title[0];
    if (!p) {
      title = plugin_->text("choose_player");
      line = plugin_->text("choose_hint");
    } else if (media) {
      title = p->title;
      line = p->artist[0] ? p->artist : plugin_->text(p->state == Player::PLAYING ? "playing" : "paused");
    } else {
      title = p->name[0] ? p->name : p->entity;
      name.clear();
      if (!p->guess)
        line = plugin_->text(p->state == Player::GONE  ? "unavailable"
                             : !p->ours                ? "not_ma"
                             : p->state == Player::OFF ? "off"
                                                       : "idle");
    }
    if (p && media && !p->ours) line = plugin_->text("not_ma");
    if (title_) ui::set_text(title_, title);
    if (line_) ui::set_text(line_, line);
    if (name_) ui::set_text(name_, name);
    cover(p, media);
    for (int a = 0; a < ACTS; ++a) {
      Key &k = keys_[a];
      if (!k.block) continue;
      const bool can = able(static_cast<Act>(a));
      switch (a) {
        case PLAY:
          k.glyph(p && p->state == Player::PLAYING ? ICON_PAUSE : ICON_PLAY);
          k.set(can, can);
          break;
        case SHUFFLE: k.set(can && p->shuffle, can); break;
        case REPEAT:
          k.glyph(p && p->repeat == '1' ? ICON_REPEAT_ONE : ICON_REPEAT);
          k.set(can && p->repeat != 'o', can);
          break;
        case HEART: k.set(loved_ && esphome::millis() - loved_ < SAID_MS, can); break;
        case QUIETER: k.glyph(p && p->muted ? ICON_MUTED : ICON_QUIETER); k.set(false, can); break;
        default: k.set(false, can); break;
      }
    }
    // The volume and the time, unless a finger holds them.
    if (volume_ && (!held_ || held_ != volume_pad_)) show_volume(p && p->volume >= 0 ? p->volume : 0, p && p->volume >= 0);
    if (seek_ && (!held_ || held_ != seek_pad_)) {
      const bool timed = media && p->duration > 0;
      const bool sought = sought_ && esphome::millis() - sought_ < SAID_MS;
      ui::show(seek_, timed);
      ui::show(from_, timed);
      ui::show(to_, timed);
      if (timed) show_time(sought ? sought_to_ : p->at(epoch), p->duration);
    }
  }

  void theme() {
    if (ground_) ui::set_fill(ground_, Tone::NORMAL, theme::TRACK);
    if (art_icon_) ui::set_color(art_icon_, theme::MUTED);
    if (title_) ui::set_color(title_, theme::INK);
    for (lv_obj_t *l : {line_, name_, from_, to_, percent_})
      if (l) ui::set_color(l, theme::MUTED);
    for (const Key &k : keys_) k.paint();
  }

  // Do what the key under the finger says; false when there is none.
  bool tap(tessera::Point at) {
    for (int a = 0; a < ACTS; ++a)
      if (keys_[a].hit(at)) {
        press(static_cast<Act>(a));
        return true;
      }
    // How loud it is, between the two keys: where players play together, each of them and all of them.
    const Key &less = keys_[QUIETER], &more = keys_[LOUDER];
    if (volume_ && shelf_->grouped() && at.x > less.x + less.w && at.x < more.x && at.y >= less.y && at.y < less.y + less.h) {
      plugin_->open("speakers", *shelf_, card_, true);
      return true;
    }
    return false;
  }
  bool repeats(tessera::Point at) const { return keys_[QUIETER].hit(at) || keys_[LOUDER].hit(at); }

  void drag(const tessera::Drag &d) {
    using D = tessera::Drag;
    Player *p = shelf_->now();
    if (!p || d.phase == D::LOST) {
      held_ = nullptr;
      return paint(tessera::epoch());
    }
    const bool volume = d.part == volume_pad_;
    // Where players play together the level is a way to all of them. A tap on a part that is dragged comes here, not to tap().
    if (volume && shelf_->grouped()) {
      if (d.phase == D::UP) plugin_->open("speakers", *shelf_, card_, true);
      return;
    }
    const int most = volume ? 100 : p->duration;
    if (most <= 0 || !(p->features & (volume ? CAN_VOLUME : CAN_SEEK))) return;
    const int wide = std::max<int>(1, volume ? volume_w_ : seek_w_);
    const int to = static_cast<int>(static_cast<int64_t>(std::clamp(d.at.x, 0, wide)) * most / wide);
    held_ = d.part;
    ui::detent(d, to, 0, most);
    if (volume) show_volume(to, true);
    else show_time(to, most);
    if (d.phase != D::UP) return;
    held_ = nullptr;
    if (volume) {
      if (p->muted) change(p, tessera::Wish::MUTED, "0");
      change(p, tessera::Wish::VOLUME, std::to_string(to));
    } else {
      JsonDocument doc;
      doc["seek_position"] = to;
      if (tessera::action("media_player.media_seek", p->entity, doc.as<JsonVariantConst>())) {
        sought_ = esphome::millis();
        sought_to_ = to;
      }
    }
  }

  void picture(lv_obj_t *place, tessera::PictureState state) {
    if (place != art_) return;
    shown_ = state == tessera::PictureState::SHOWN;
    ui::show(art_icon_, !shown_);
  }

 private:
  // One cell or a row of cells: the cover, the words and, where they fit, the keys play and next. A tap opens the card.
  void low(lv_obj_t *parent, int x0, int y0, int w, int h) {
    const int gap = ui::px(8), th = ui::line_height(Font::TITLE), bh = ui::line_height(Font::BODY);
    int left = x0, right = x0 + w;
    if (w >= ui::mm(40)) {
      const int key = std::min(h, ui::mm(11));
      const int n = w >= ui::mm(56) ? 2 : 1;
      right -= n * key + (n - 1) * gap;
      put(PLAY, parent, right, y0 + (h - key) / 2, key, key);
      if (n == 2) put(NEXT, parent, right + key + gap, y0 + (h - key) / 2, key, key);
      right -= gap;
      const int side = std::min(h, ui::mm(16));
      art(parent, x0, y0 + (h - side) / 2, side);
      left += side + gap;
    }
    const int y = y0 + std::max(0, (h - th - bh) / 2);
    title_ = words(parent, Font::TITLE, theme::INK, left, y, right - left);
    ui::marquee(title_);
    line_ = words(parent, Font::BODY, theme::MUTED, left, y + th, right - left);
  }

  // The cover and the words: beside each other, or on a standing room under each other.
  void info(lv_obj_t *parent, int x0, int y0, int w, int h, bool large) {
    const int gap = ui::px(12);
    const Font tf = large ? Font::HEADLINE : Font::TITLE, lf = large ? Font::BODY_LARGE : Font::BODY;
    const int th = ui::line_height(tf), lh = ui::line_height(lf), bh = ui::line_height(small_);
    const int time = std::max(bh, ui::mm(card_ ? 9 : 4));
    const int bare = th + lh;
    // Whichever way gives the larger cover, and beside it only where the time has its width too.
    const int stood = std::min(w, h - bare - bh - time - 2 * gap), lying = std::min(h, w * 42 / 100);
    const bool under = stood >= lying || (stood >= ui::mm(12) && w - lying - gap < ui::mm(28));
    const int side = under ? stood : lying;
    int x = x0, y = y0, tw = w, room = h;
    if (under) {
      art(parent, x0 + (w - side) / 2, y0, side);
      y += side + gap;
      room -= side + gap;
    } else {
      art(parent, x0, y0 + (h - side) / 2, side);
      x += side + gap;
      tw -= side + gap;
    }
    const bool timed = room >= bare + time + ui::px(4) && tw >= ui::mm(26);
    const bool named = room >= bare + bh + (timed ? time + ui::px(4) : 0);
    const int all = bare + (timed ? time + ui::px(4) : 0) + (named ? bh : 0);
    y += std::max(0, (room - all) / 2);
    if (named) {
      name_ = words(parent, small_, theme::MUTED, x, y, tw);
      y += bh;
    }
    title_ = words(parent, tf, theme::INK, x, y, tw);
    ui::marquee(title_);
    y += th;
    line_ = words(parent, lf, theme::MUTED, x, y, tw);
    y += lh + ui::px(4);
    if (under)
      for (lv_obj_t *l : {name_, title_, line_})
        if (l) lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    if (!timed) return;
    const int cw = ui::text_width("0:00:00", small_) + 2, bar = std::max(3, ui::px(5));
    from_ = words(parent, small_, theme::MUTED, x, y + (time - bh) / 2, cw);
    to_ = words(parent, small_, theme::MUTED, x + tw - cw, y + (time - bh) / 2, cw);
    lv_obj_set_style_text_align(to_, LV_TEXT_ALIGN_RIGHT, 0);
    seek_w_ = tw - 2 * cw - ui::px(8);
    if (card_) seek_pad_ = pad(parent, x + cw + ui::px(4), y, seek_w_, time);
    seek_ = ui::level(parent, Hue::BLUE);
    lv_obj_set_size(seek_, seek_w_, bar);
    lv_obj_set_pos(seek_, x + cw + ui::px(4), y + (time - bar) / 2);
  }

  // Quieter, the level, how loud in words, louder.
  void volume_row(lv_obj_t *parent, int x0, int y, int w, int key) {
    const int gap = ui::px(10), kw = std::min(key * 5 / 4, w / 5), pw = ui::text_width("100%", small_) + 2;
    const int bh = ui::line_height(small_), bar = std::max(4, ui::px(8));
    put(QUIETER, parent, x0, y, kw, key);
    put(LOUDER, parent, x0 + w - kw, y, kw, key);
    const int x = x0 + kw + gap;
    volume_w_ = w - 2 * kw - 3 * gap - pw;
    if (card_) volume_pad_ = pad(parent, x, y, volume_w_, key);
    volume_ = ui::level(parent, Hue::BLUE);
    lv_obj_set_size(volume_, volume_w_, bar);
    lv_obj_set_pos(volume_, x, y + (key - bar) / 2);
    percent_ = words(parent, small_, theme::MUTED, x + volume_w_ + gap, y + (key - bh) / 2, pw);
    lv_obj_set_style_text_align(percent_, LV_TEXT_ALIGN_RIGHT, 0);
  }

  // The keys, as many as a finger can tell apart: previous, play and next first, then the volume where it has no row of its
  // own, then shuffle, repeat and the heart.
  void controls(lv_obj_t *parent, int x0, int y, int w, int key, bool volume) {
    const int fit = (w + ui::px(6)) / (ui::mm(8) + ui::px(6));
    const bool heart = shelf_->button[0];
    std::initializer_list<Act> three = {PREVIOUS, PLAY, NEXT};
    if (volume) {
      if (heart && fit >= 6) return row(parent, x0, y, w, key, {SHUFFLE, PREVIOUS, PLAY, NEXT, REPEAT, HEART});
      if (fit >= 5) return row(parent, x0, y, w, key, {SHUFFLE, PREVIOUS, PLAY, NEXT, REPEAT});
      return row(parent, x0, y, w, key, three);
    }
    if (heart && fit >= 8) return row(parent, x0, y, w, key, {SHUFFLE, PREVIOUS, PLAY, NEXT, REPEAT, HEART, QUIETER, LOUDER});
    if (fit >= 7) return row(parent, x0, y, w, key, {SHUFFLE, PREVIOUS, PLAY, NEXT, REPEAT, QUIETER, LOUDER});
    if (fit >= 5) return row(parent, x0, y, w, key, {PREVIOUS, PLAY, NEXT, QUIETER, LOUDER});
    row(parent, x0, y, w, key, three);
  }

  void row(lv_obj_t *parent, int x0, int y, int w, int h, std::initializer_list<Act> acts, bool say = false) {
    const int n = acts.size(), gap = ui::px(6), kw = (w - (n - 1) * gap) / n;
    // The words on all of them or on none.
    static const char *const WORDS[] = {"library", "queue", "speakers"};
    if (say)
      for (const char *word : WORDS)
        say = say && ui::line_height(Font::ICON_SMALL) + ui::px(18) + ui::text_width(plugin_->text(word), small_) + 2 <= kw;
    int i = 0;
    for (const Act a : acts) {
      put(a, parent, x0 + i * (kw + gap), y, kw, h);
      if (say) keys_[a].say(plugin_->text(WORDS[a - LIBRARY]), small_);
      ++i;
    }
  }

  void put(Act a, lv_obj_t *parent, int x, int y, int w, int h) {
    static constexpr uint32_t GLYPHS[ACTS] = {ICON_PREVIOUS, ICON_PLAY,    ICON_NEXT,   ICON_SHUFFLE,
                                              ICON_REPEAT,   ICON_HEART,   ICON_QUIETER, ICON_LOUDER,
                                              ICON_LIBRARY,  ICON_QUEUE,   ICON_SPEAKERS};
    keys_[a].make(parent, x, y, w, h, GLYPHS[a]);
  }

  static lv_obj_t *words(lv_obj_t *parent, Font face, theme::Role role, int x, int y, int w) {
    lv_obj_t *l = ui::label(parent, face, role);
    lv_obj_set_width(l, std::max(1, w));
    lv_obj_set_pos(l, x, y);
    return l;
  }

  // What a finger drags over a thin line: a room as high as a finger that shows nothing itself.
  static lv_obj_t *pad(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = ui::block(parent, theme::TRACK);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    ui::takes_drag(o, tessera::Drags::ACROSS);
    return o;
  }

  void art(lv_obj_t *parent, int x, int y, int side) {
    side_ = side;
    ground_ = ui::block(parent, theme::TRACK);
    lv_obj_remove_flag(ground_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(ground_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(ground_, 0, 0);
    lv_obj_set_size(ground_, side, side);
    lv_obj_set_pos(ground_, x, y);
    art_icon_ = ui::label(ground_, Font::ICON, theme::MUTED);
    lv_obj_set_width(art_icon_, side);
    lv_obj_set_style_text_align(art_icon_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(art_icon_, 0, (side - ui::line_height(Font::ICON)) / 2);
    ui::set_text(art_icon_, ui::icon(ICON_MUSIC));
    if (!ui::pictures()) return;
    art_ = ui::picture(parent, tessera::Placeholder::NONE);
    lv_obj_set_size(art_, side, side);
    lv_obj_set_pos(art_, x, y);
  }

  // The cover of what plays. The app gives a plugin the cover of the tile's own player alone: a player that plays together
  // with it has the same one, any other shows the icon. `cover:` is one address whatever plays, and the screen asks only
  // for a picture it does not have: every new track makes the place up to three pixels smaller than the last one's, so it
  // is another picture.
  void cover(const Player *p, bool media) {
    if (!art_) return;
    const Player &first = shelf_->players[0];
    const bool own = media && shelf_->beside() && first.state >= Player::PAUSED && first.title[0];
    if (own) {
      uint32_t track = 2166136261u;
      for (const char *t : {first.title, first.artist})
        for (; *t; ++t) track = (track ^ static_cast<uint8_t>(*t)) * 16777619u;
      if (track != track_) {
        track_ = track;
        turn_ = (turn_ + 1 + track % 15) % 16;
        lv_obj_set_size(art_, side_ - turn_ % 4, side_ - turn_ / 4);
      }
      ui::set_picture(art_, std::string("cover:") + first.entity);
    } else {
      ui::set_picture(art_, "");
      shown_ = false;
      track_ = 0;
    }
    ui::show(art_, own);
    ui::show(art_icon_, !own || !shown_);
  }

  void show_volume(int percent, bool known) {
    ui::show(volume_, known);
    ui::set_level(volume_, percent / 100.0f);
    ui::set_text(percent_, known ? std::to_string(percent) + "%" : "");
  }
  void show_time(int32_t at, int32_t of) {
    ui::set_level(seek_, of > 0 ? std::clamp(static_cast<float>(at) / of, 0.0f, 1.0f) : 0.0f);
    ui::set_text(from_, clock_of(at));
    ui::set_text(to_, clock_of(of));
  }

  bool able(Act a) const {
    const Player *p = shelf_->now();
    if (a == SPEAKERS) return shelf_->count > 0;
    if (!p || p->state == Player::GONE) return false;
    switch (a) {
      case PREVIOUS: return p->features & CAN_PREVIOUS;
      case NEXT: return p->features & CAN_NEXT;
      case SHUFFLE: return p->features & CAN_SHUFFLE;
      case REPEAT: return p->features & CAN_REPEAT;
      case QUIETER:
      case LOUDER: return p->features & CAN_VOLUME && p->volume >= 0;
      case HEART: return shelf_->active == 0 && p->state >= Player::PAUSED && p->title[0];
      case LIBRARY:
      case QUEUE: return p->ours;
      default: return true;
    }
  }

  // A value a finger changes. The core shows it at once for the tile's own player; the other one is asked for only every
  // few seconds, so it is changed here.
  void change(Player *p, tessera::Wish what, const std::string &value) {
    using W = tessera::Wish;
    if (!tessera::wish(p->entity, what, value) || shelf_->active == 0) return;
    p->touched = std::max<uint32_t>(1, esphome::millis());
    if (what == W::PLAYING) {
      p->position = p->at(tessera::epoch());
      p->position_at = tessera::epoch();
      p->state = value == "1" ? Player::PLAYING : Player::PAUSED;
    }
    if (what == W::MUTED) p->muted = value == "1";
    if (what == W::SHUFFLE) p->shuffle = value == "1";
    if (what == W::REPEAT) p->repeat = repeat_of(value.c_str());
    if (what == W::VOLUME) p->volume = atoi(value.c_str());
    paint(tessera::epoch());
  }

  void press(Act a) {
    if (!able(a)) return;
    Player *p = shelf_->now();
    switch (a) {
      case PREVIOUS: tessera::action("media_player.media_previous_track", p->entity); break;
      case NEXT: tessera::action("media_player.media_next_track", p->entity); break;
      case PLAY: change(p, tessera::Wish::PLAYING, p->state == Player::PLAYING ? "0" : "1"); break;
      case SHUFFLE: change(p, tessera::Wish::SHUFFLE, p->shuffle ? "0" : "1"); break;
      case REPEAT:
        change(p, tessera::Wish::REPEAT, p->repeat == 'o' ? "all" : p->repeat == 'a' ? "one" : "off");
        break;
      case QUIETER:
      case LOUDER:
        if (p->muted) change(p, tessera::Wish::MUTED, "0");
        else change(p, tessera::Wish::VOLUME, std::to_string(std::clamp(p->volume + (a == LOUDER ? 5 : -5), 0, 100)));
        break;
      case HEART:
        if (tessera::action("button.press", shelf_->button)) loved_ = std::max<uint32_t>(1, esphome::millis());
        paint(tessera::epoch());
        break;
      case LIBRARY: plugin_->open("library", *shelf_, card_); break;
      case QUEUE: plugin_->open("queue", *shelf_, card_); break;
      case SPEAKERS: plugin_->open("speakers", *shelf_, card_); break;
      default: break;
    }
  }

  MusicAssistant *plugin_;
  Shelf *shelf_ = nullptr;
  bool card_ = false, shown_ = false;
  Font small_ = Font::BODY;
  int side_ = 0, turn_ = 0, volume_w_ = 0, seek_w_ = 0;
  uint32_t track_ = 0, loved_ = 0, sought_ = 0;
  int32_t sought_to_ = 0;
  Key keys_[ACTS];
  lv_obj_t *ground_{}, *art_{}, *art_icon_{}, *title_{}, *line_{}, *name_{}, *from_{}, *to_{}, *seek_{}, *seek_pad_{};
  lv_obj_t *volume_{}, *volume_pad_{}, *percent_{}, *held_{};
};

class PlayerTile : public tessera::Tile {
 public:
  explicit PlayerTile(MusicAssistant *plugin) : plugin_(plugin), face_(plugin) {}
  void create(const tessera::TileContext &c) override {
    shelf_ = plugin_->shelf(c.tile);
    shelf_->set(c);
    face_.make(shelf_, c.parent, 0, 0, c.width, c.height, false);
    face_.paint(tessera::epoch());
  }
  void on_state(JsonObjectConst data) override {
    shelf_->read(data);
    face_.paint(tessera::epoch());
  }
  void on_tick(uint32_t epoch) override {
    plugin_->follow(shelf_);
    face_.paint(epoch);
  }
  void on_theme() override { face_.theme(); }
  bool tap_repeats() override { return face_.repeats(tessera::tap_point()); }
  void on_tap() override {
    if (!face_.tap(tessera::tap_point())) plugin_->open("player", *shelf_, false);
  }
  void on_picture(lv_obj_t *place, tessera::PictureState state) override { face_.picture(place, state); }

 private:
  MusicAssistant *plugin_;
  Shelf *shelf_ = nullptr;
  Face face_;
};

class PlayerCard : public tessera::Card {
 public:
  explicit PlayerCard(MusicAssistant *plugin) : plugin_(plugin), face_(plugin) {}
  void open(const tessera::CardContext &c) override {
    shelf_ = plugin_->shelf(c);
    const int pad = ui::px(12);
    const bool ways = face_.make(shelf_, c.parent, pad, ui::px(4), c.width - 2 * pad, c.height - pad - ui::px(4), true);
    face_.paint(tessera::epoch());
    if (ways) return;
    // Places count from the edge, so the three read as they do on the tile.
    tessera::set_bar_key(0, ICON_SPEAKERS);
    tessera::set_bar_key(1, ICON_QUEUE);
    tessera::set_bar_key(2, ICON_LIBRARY);
  }
  void on_state(JsonObjectConst data) override {
    shelf_->read(data);
    face_.paint(tessera::epoch());
  }
  void on_tick(uint32_t epoch) override {
    plugin_->follow(shelf_);
    face_.paint(epoch);
  }
  void on_theme() override { face_.theme(); }
  bool tap_repeats() override { return face_.repeats(tessera::tap_point()); }
  void on_tap() override { face_.tap(tessera::tap_point()); }
  void on_drag(const tessera::Drag &drag) override { face_.drag(drag); }
  void on_picture(lv_obj_t *place, tessera::PictureState state) override { face_.picture(place, state); }
  void on_bar_key(int place) override {
    plugin_->open(place == 0 ? "speakers" : place == 1 ? "queue" : "library", *shelf_, true);
  }

 private:
  MusicAssistant *plugin_;
  Shelf *shelf_ = nullptr;
  Face face_;
};

// ---- the lists ----

// A row of a list: an icon, a name, a line under it, and up to two keys at its right.
struct Row {
  lv_obj_t *block = nullptr, *icon = nullptr, *name = nullptr, *line = nullptr;
  lv_obj_t *level = nullptr, *pad = nullptr, *percent = nullptr;   // how loud (loud())
  Key keys[2];
  int x = 0, y = 0, w = 0, h = 0, keyed = 0;

  void make(lv_obj_t *parent, int x_, int y_, int w_, int h_, uint32_t first = 0, uint32_t second = 0) {
    x = x_, y = y_, w = w_, h = h_;
    keyed = (first ? 1 : 0) + (second ? 1 : 0);
    block = ui::block(parent, theme::CARD);
    lv_obj_remove_flag(block, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(block, 0, 0);
    lv_obj_set_size(block, w, h);
    lv_obj_set_pos(block, x, y);
    ui::takes_taps(block);
    const int in = ui::px(8), iw = ui::line_height(Font::ICON), kh = std::min(h - ui::px(4), ui::mm(9)), kw = std::max(kh, ui::mm(8));
    icon = ui::label(block, Font::ICON, theme::MUTED);
    lv_obj_set_pos(icon, in, (h - iw) / 2);
    int right = w;
    for (int i = keyed - 1; i >= 0; --i) {
      right -= kw + ui::px(4);
      keys[i].make(parent, x + right, y + (h - kh) / 2, kw, kh, i ? second : first, Font::ICON_SMALL);
    }
    const int left = in + iw + ui::px(8), tw = std::max(1, right - left - ui::px(6));
    name = ui::label(block, Font::TITLE, theme::INK);
    line = ui::label(block, Font::BODY, theme::MUTED);
    lv_obj_set_width(name, tw);
    lv_obj_set_width(line, tw);
    left_ = left;
    room_ = tw;
  }
  // `bare`: its keys are away, so the words have their room too.
  void show(uint32_t glyph, const char *title, const std::string &under, bool bare = false) {
    ui::set_text(icon, ui::icon(glyph));
    lv_obj_set_width(name, bare ? w - left_ - ui::px(8) : room_);
    lv_obj_set_width(line, bare ? w - left_ - ui::px(8) : room_);
    ui::set_text(name, title);
    ui::set_text(line, under);
    // A row of one line has its name in the middle.
    const int th = ui::line_height(Font::TITLE), bh = ui::line_height(Font::BODY);
    const bool two = !under.empty() && th + bh <= h;
    ui::show(line, two);
    const int top = (h - th - (two ? bh : 0)) / 2;
    lv_obj_set_pos(name, left_, top);
    lv_obj_set_pos(line, left_, top + th);
    ui::show(block, true);
    for (int i = 0; i < keyed; ++i) ui::show(keys[i].block, !bare);
  }
  // The row can show a volume too: a level a finger drags over the words' whole room, and the percents beside the name.
  void loud(lv_obj_t *parent) {
    const int bar = std::max(4, ui::px(6));
    level = ui::level(parent, Hue::BLUE);
    lv_obj_set_size(level, room_, bar);
    lv_obj_set_pos(level, x + left_, y + h - bar - std::max(ui::px(5), (h - ui::line_height(Font::TITLE) - bar) / 3));
    percent = ui::label(parent, Font::BODY, theme::MUTED);
    percent_w_ = ui::text_width("100%", Font::BODY) + 2;
    lv_obj_set_width(percent, percent_w_);
    lv_obj_set_style_text_align(percent, LV_TEXT_ALIGN_RIGHT, 0);
    pad = ui::block(parent, theme::TRACK);
    lv_obj_set_style_bg_opa(pad, LV_OPA_TRANSP, 0);
    lv_obj_set_size(pad, room_, h);
    lv_obj_set_pos(pad, x + left_, y);
    ui::takes_drag(pad, tessera::Drags::ACROSS);
    quiet();
  }
  void quiet() const {
    for (lv_obj_t *o : {level, pad, percent})
      if (o) ui::show(o, false);
  }
  int wide() const { return room_; }
  // `volume` -1: not known.
  void volume(uint32_t glyph, const char *title, int volume, bool able) {
    show(glyph, title, "");
    const int th = ui::line_height(Font::TITLE), top = std::max(ui::px(1), (h - th - ui::px(12)) / 2);
    lv_obj_set_width(name, std::max(1, room_ - percent_w_ - ui::px(6)));
    lv_obj_set_pos(name, left_, top);
    lv_obj_set_pos(percent, x + left_ + room_ - percent_w_, y + top + (th - ui::line_height(Font::BODY)) / 2);
    sound(volume);
    ui::show(percent, true);
    ui::show(pad, able);
  }
  void sound(int volume) const {
    ui::set_level(level, std::max(0, volume) / 100.0f);
    ui::show(level, volume >= 0);
    ui::set_text(percent, volume >= 0 ? std::to_string(volume) + "%" : "");
  }
  void there(bool on) const {
    ui::show(block, on);
    for (int i = 0; i < keyed; ++i) ui::show(keys[i].block, on);
    if (!on) quiet();
  }
  void theme() const {
    ui::set_fill(block, Tone::NORMAL, theme::CARD);
    ui::set_color(icon, theme::MUTED);
    ui::set_color(name, theme::INK);
    ui::set_color(line, theme::MUTED);
    if (percent) ui::set_color(percent, theme::MUTED);
    for (int i = 0; i < keyed; ++i) keys[i].paint();
  }
  bool hit(tessera::Point p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }

 private:
  int left_ = 0, room_ = 0, percent_w_ = 0;
};

// What the lists share: the shelf, a note in the middle while there is nothing to show, and Back to the player's card.
class ListCard : public tessera::Card {
 public:
  explicit ListCard(MusicAssistant *plugin) : plugin_(plugin), back_(plugin->from_player) {}
  bool on_back() override {
    if (!back_) return false;
    plugin_->open("player", *shelf_, false);
    return true;
  }

 protected:
  static constexpr int MOST = 16;   // rows on one page of a list

  void begin(const tessera::CardContext &c) {
    shelf_ = plugin_->shelf(c);
    pad_ = ui::px(12);
    width_ = c.width - 2 * pad_;
  }
  // The rows from `top` to `foot`, in two columns on a wide glass, at most `most`; and the note in their middle.
  void rows(lv_obj_t *parent, int top, int foot, int most, uint32_t first = 0, uint32_t second = 0) {
    const int gap = ui::px(4), columns = width_ >= ui::mm(120) ? 2 : 1, room = foot - top;
    // A small glass takes the lowest row a finger still hits, so that a page has more than one.
    const int row = room < 4 * (ui::mm(9) + gap) ? ui::mm(7) : ui::mm(9);
    const int least = std::max(row, ui::line_height(Font::TITLE) + ui::line_height(Font::BODY) + ui::px(4));
    const int lines = std::clamp((room + gap) / (least + gap), 1, std::max(1, most / columns));
    const int h = std::min((room + gap) / lines - gap, least * 3 / 2), w = (width_ - (columns - 1) * gap) / columns;
    count_ = std::min(MOST, lines * columns);
    for (int i = 0; i < count_; ++i) {
      row_[i].make(parent, pad_ + i / lines * (w + gap), top + i % lines * (h + gap), w, h, first, second);
      row_[i].there(false);
    }
    note_ = ui::text(parent, Font::BODY_LARGE, theme::MUTED);
    const int nh = 3 * ui::line_height(Font::BODY_LARGE);
    lv_obj_set_size(note_, width_, nh);
    lv_obj_set_style_text_align(note_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(note_, pad_, top + std::max(0, (room - nh) / 2));
    ui::show(note_, false);
  }
  void say(const char *key) {
    ui::set_text(note_, *key ? plugin_->text(key) : "");
    ui::show(note_, *key);
    if (*key)
      for (int i = 0; i < count_; ++i) row_[i].there(false);
  }
  lv_obj_t *foot(lv_obj_t *parent, int height) {
    lv_obj_t *p = ui::pager(parent);
    lv_obj_set_size(p, width_, ui::mm(7));
    lv_obj_set_pos(p, pad_, height - ui::mm(7));
    return p;
  }
  void recolor() {
    for (int i = 0; i < count_; ++i) row_[i].theme();
    ui::set_color(note_, theme::MUTED);
  }

  MusicAssistant *plugin_;
  Shelf *shelf_ = nullptr;
  bool back_;
  int pad_ = 0, width_ = 0, count_ = 0;
  Row row_[MOST];
  lv_obj_t *note_{};
};

// The library: a key per kind on top, the heart in the top bar for the favourites alone, a page of items. A tap on an item
// plays it now, its key at the right opens what else can be done with it. The screen keeps the page it shows and nothing
// more: another page is asked again, so a library of thousands costs no memory.
class LibraryCard : public ListCard, public Listener {
 public:
  using ListCard::ListCard;
  ~LibraryCard() override {
    if (plugin_->listener == this) plugin_->listener = nullptr;
  }

  void open(const tessera::CardContext &c) override {
    begin(c);
    plugin_->listener = this;
    const int gap = ui::px(5), key = ui::mm(c.height < ui::mm(60) ? 7 : 9), top = 0;
    kinds_ = std::clamp((width_ + gap) / (ui::mm(7) + gap), 1, KIND_COUNT);
    const int kw = (width_ - (kinds_ - 1) * gap) / kinds_;
    for (int i = 0; i < kinds_; ++i) chip_[i].make(c.parent, pad_ + i * (kw + gap), top, kw, key, KINDS[i].icon, Font::ICON_SMALL);
    if (plugin_->kind >= kinds_) plugin_->kind = 0;
    pager_ = foot(c.parent, c.height);
    rows(c.parent, top + key + ui::px(5), c.height - ui::mm(7), MOST, ICON_MORE);
    load(0);
  }

  void on_state(JsonObjectConst data) override { shelf_->read(data); }

  void on_tick(uint32_t) override {
    const uint32_t now = esphome::millis();
    if (asked_ && now - asked_at_ > ANSWER_MS) fail("no_answer");
    if (said_ >= 0 && now - said_at_ > SAID_MS) {
      said_ = -1;
      paint();
    }
  }
  void on_theme() override {
    recolor();
    for (int i = 0; i < kinds_; ++i) chip_[i].paint();
  }
  void on_bar_key(int) override {
    plugin_->favorites = !plugin_->favorites;
    load(0);
  }
  bool tap_repeats() override { return ui::pager_step(pager_) != 0; }

  void on_tap() override {
    const tessera::Point at = tessera::tap_point();
    if (const int step = ui::pager_step(pager_)) return load(std::max(0, page_ + step));
    for (int i = 0; i < kinds_; ++i)
      if (chip_[i].hit(at)) {
        plugin_->kind = i;
        return load(0);
      }
    if (failed_) return load(page_);
    const Player *p = shelf_->now();
    for (int i = 0; i < std::min(count_, have_); ++i) {
      if (!p || !row_[i].hit(at)) continue;
      if (row_[i].keys[0].hit(at)) return more(i, *p);
      sent_ = plugin_->play(*p, items_[i], KINDS[plugin_->kind].type, How::NOW);
      said_ = i;
      said_at_ = esphome::millis();
      return paint();
    }
  }

  void on_answer(JsonObjectConst m) override {
    if (!asked_ || (m["re"] | 0u) != asked_) return;
    asked_ = 0;
    if (!(m["ok"] | false)) {
      // The integration may have been set up anew: ask for its id again the next time.
      plugin_->entry[0] = 0;
      return fail("no_answer");
    }
    if (!plugin_->entry[0]) return plugin_->take_entry(m) ? ask() : fail("no_integration");
    JsonObjectConst r = m["result"];
    int got = 0;
    for (; got < wanted_ && have_ <= count_; ++got) {
      const char n[] = {'n', static_cast<char>('0' + got), 0}, u[] = {'u', n[1], 0}, a[] = {'a', n[1], 0};
      if (r[n].isNull()) break;
      Item &item = items_[have_++];
      copy(item.name, r[n] | "");
      copy(item.uri, r[u] | "");
      copy(item.artist, r[a] | "");
    }
    // One item more than the page shows says that there is a next page.
    if (got == wanted_ && have_ <= count_) ask();
    paint();
  }

 private:
  static constexpr int ASK = 4;   // items an answer holds (the manifest's `answers`)

  void load(int page) {
    page_ = page;
    have_ = 0;
    said_ = -1;
    failed_ = false;
    tessera::set_bar_key(0, ICON_HEART, plugin_->favorites ? Tone::ACCENT : Tone::NORMAL);
    for (int i = 0; i < kinds_; ++i) chip_[i].set(i == plugin_->kind);
    ask();
    paint();
  }

  void ask() {
    if (!plugin_->entry[0]) {
      asked_ = plugin_->ask_entry();
    } else {
      JsonDocument d;
      wanted_ = std::min(ASK, count_ + 1 - have_);
      d["ask"] = "call_service:music_assistant.get_library";
      JsonObject data = d["data"].to<JsonObject>();
      data["config_entry_id"] = plugin_->entry;
      data["media_type"] = KINDS[plugin_->kind].type;
      data["limit"] = wanted_;
      data["offset"] = page_ * count_ + have_;
      data["order_by"] = shelf_->order[0] ? shelf_->order : "sort_name";
      if (plugin_->favorites) data["favorite"] = true;
      asked_ = tessera::send(plugin_, d.as<JsonObjectConst>());
    }
    asked_at_ = esphome::millis();
    if (!asked_) fail("no_answer");
  }

  void fail(const char *why) {
    asked_ = 0;
    // What came already stays; only an empty page says what went wrong.
    failed_ = !have_;
    if (failed_) say(why);
  }

  void more(int i, const Player &p);

  void paint() {
    if (failed_) return;
    const int shown = std::min(have_, count_);
    say(shown ? "" : asked_ ? "loading" : plugin_->favorites ? "no_favorites" : "empty");
    for (int i = 0; i < count_; ++i) {
      if (i >= shown) {
        row_[i].there(false);
        continue;
      }
      const bool now = i == said_;
      row_[i].show(now && sent_ ? ICON_CHECK : KINDS[plugin_->kind].icon, items_[i].name,
                   now ? plugin_->text(sent_ ? "starting" : "not_sent") : items_[i].artist);
      row_[i].keys[0].paint();
    }
    ui::set_pages(pager_, page_, page_ + 1 + (have_ > count_ ? 1 : 0));
  }

  int kinds_ = 0, page_ = 0, have_ = 0, wanted_ = 0, said_ = -1;
  bool failed_ = false, sent_ = false;
  uint32_t asked_ = 0, asked_at_ = 0, said_at_ = 0;
  Key chip_[KIND_COUNT];
  Item items_[MOST + 1];
  lv_obj_t *pager_{};
};

// What can be done with one item: play it now, after this track, at the end of the queue, or music like it.
class ItemPopup : public tessera::Popup {
 public:
  explicit ItemPopup(MusicAssistant *plugin) : plugin_(plugin) {}
  void open(const tessera::PopupContext &c) override {
    title_ = ui::label(c.parent, Font::TITLE, theme::INK);
    lv_obj_set_width(title_, c.width - c.corner);
    lv_obj_set_pos(title_, 0, (c.key - ui::line_height(Font::TITLE)) / 2);
    ui::set_text(title_, plugin_->picked.name);
    static constexpr struct { How how; uint32_t icon; const char *word; } WAYS[] = {
        {How::NOW, ICON_PLAY, "play_now"}, {How::NEXT, ICON_PLAY_NEXT, "play_next"},
        {How::ADD, ICON_PLUS, "add_queue"}, {How::RADIO, ICON_RADIO, "start_radio"}};
    count_ = KINDS[plugin_->picked_kind].radio ? 4 : 3;
    const int gap = ui::px(6), top = c.key + ui::px(8);
    const int h = std::min(ui::mm(11), (c.height - top + gap) / count_ - gap);
    for (int i = 0; i < count_; ++i) {
      way_[i].make(c.parent, 0, top + i * (h + gap), c.width, h, WAYS[i].icon, Font::ICON_SMALL);
      way_[i].say(plugin_->text(WAYS[i].word), Font::BODY_LARGE);
    }
  }
  void on_theme() override {
    ui::set_color(title_, theme::INK);
    for (int i = 0; i < count_; ++i) way_[i].paint();
  }
  void on_tap() override {
    const tessera::Point at = tessera::tap_point();
    for (int i = 0; i < count_; ++i) {
      if (!way_[i].hit(at)) continue;
      if (plugin_->play(plugin_->picked_player, plugin_->picked, KINDS[plugin_->picked_kind].type, static_cast<How>(i)))
        tessera::close_popup(plugin_);
      else
        ui::set_text(title_, plugin_->text("not_sent"));
      return;
    }
  }

 private:
  MusicAssistant *plugin_;
  int count_ = 0;
  Key way_[4];
  lv_obj_t *title_{};
};

void LibraryCard::more(int i, const Player &p) {
  plugin_->picked = items_[i];
  plugin_->picked_kind = plugin_->kind;
  plugin_->picked_player = p;
  MusicAssistant *plugin = plugin_;
  tessera::show_popup(plugin, [plugin]() { return new ItemPopup(plugin); });
}

// What plays now and what comes after it, as Music Assistant has it. To read: Home Assistant 2026.12 has no action that
// jumps to an item of the queue.
class QueueCard : public ListCard, public Listener {
 public:
  using ListCard::ListCard;
  ~QueueCard() override {
    if (plugin_->listener == this) plugin_->listener = nullptr;
  }
  void open(const tessera::CardContext &c) override {
    begin(c);
    plugin_->listener = this;
    pager_ = foot(c.parent, c.height);
    rows(c.parent, ui::px(4), c.height - ui::mm(7) - ui::px(8), ASK);
    playing();
    load(0);
  }
  void on_state(JsonObjectConst data) override {
    shelf_->read(data);
    // Another track: the list starts at it.
    if (playing()) load(0);
  }
  void on_tick(uint32_t) override {
    plugin_->follow(shelf_);
    if (shelf_->active && playing()) load(0);
    if (asked_ && esphome::millis() - asked_at_ > ANSWER_MS) {
      asked_ = 0;
      failed_ = true;
      say("no_answer");
    }
  }
  void on_theme() override { recolor(); }
  bool tap_repeats() override { return ui::pager_step(pager_) != 0; }
  void on_tap() override {
    if (const int step = ui::pager_step(pager_)) return load(std::max(0, page_ + step));
    if (failed_) load(page_);
  }
  void on_answer(JsonObjectConst m) override {
    if (!asked_ || (m["re"] | 0u) != asked_) return;
    asked_ = 0;
    JsonObjectConst r = m["result"];
    if (!(m["ok"] | false) || r["total"].isNull()) {
      failed_ = true;
      return say("queue_failed");
    }
    const int total = r["total"] | 0, index = r["index"] | 0;
    if (first_ != index) {
      // The first answer says where the queue is: ask again from there.
      first_ = index;
      if (page_ * count_ + index != from_) return ask();
    }
    const Player *p = shelf_->now();
    const char *doing = !p || p->state < Player::PAUSED ? nullptr : p->state == Player::PLAYING ? "playing" : "paused";
    int shown = 0;
    for (; shown < count_; ++shown) {
      const char n[] = {'n', static_cast<char>('0' + shown), 0};
      if (r[n].isNull()) break;
      const bool now = !page_ && !shown;
      row_[shown].show(now ? ICON_PLAY : KINDS[3].icon, r[n] | "",
                       now && doing ? plugin_->text(doing) : "");
    }
    for (int i = shown; i < count_; ++i) row_[i].there(false);
    say(shown ? "" : "queue_empty");
    const int left = std::max(1, total - first_);
    ui::set_pages(pager_, page_, std::max(page_ + 1, (left + count_ - 1) / count_));
  }

 private:
  static constexpr int ASK = 9;   // items an answer holds (the manifest's `answers`)

  // Whether another track plays than at the last call.
  bool playing() {
    const Player *p = shelf_->now();
    const char *title = p ? p->title : "";
    if (!strcmp(title, title_)) return false;
    copy(title_, title);
    return true;
  }
  void load(int page) {
    page_ = page;
    failed_ = false;
    if (!page) first_ = -1;
    if (!row_[0].block || lv_obj_has_flag(row_[0].block, LV_OBJ_FLAG_HIDDEN)) say("loading");
    ask();
  }
  void ask() {
    const Player *p = shelf_->now();
    JsonDocument d;
    d["ask"] = "call_service:music_assistant.get_queue";
    d["data"]["entity_id"] = p ? p->entity : "";
    d["data"]["limit"] = count_;
    from_ = page_ * count_ + std::max(0, first_);
    d["data"]["offset"] = from_;
    asked_ = p ? tessera::send(plugin_, d.as<JsonObjectConst>()) : 0;
    asked_at_ = esphome::millis();
    if (asked_) return;
    failed_ = true;
    say("no_answer");
  }

  int page_ = 0, first_ = -1, from_ = 0;
  bool failed_ = false;
  uint32_t asked_ = 0, asked_at_ = 0;
  char title_[TEXT] = {};
  lv_obj_t *pager_{};
};

// Every player of Music Assistant, as its own app lists them. A tap on one makes it the player the tile works on; its first
// key moves the music there, its second lets it play along with the player of the tile, or no longer. Home Assistant is
// asked for the entities of the integration, and then player by player how it is: the tile's own comes first and by
// itself, the others in the order of their ids, and what is on the glass is asked again while the card is open.
// Where players play together, a key in the top bar turns the list into their volumes: the group's first, then each one's.
class SpeakersCard : public ListCard, public Listener {
 public:
  using ListCard::ListCard;
  ~SpeakersCard() override {
    if (plugin_->listener == this) plugin_->listener = nullptr;
  }
  void open(const tessera::CardContext &c) override {
    begin(c);
    plugin_->listener = this;
    pager_ = foot(c.parent, c.height);
    rows(c.parent, ui::px(4), c.height - ui::mm(7), MOST, ICON_MOVE, ICON_PLUS);
    for (int i = 0; i < count_; ++i) row_[i].loud(c.parent);
    // The note goes under the first row, which is the tile's own player.
    lv_obj_set_y(note_, row_[0].y + row_[0].h + ui::px(12));
    list();
    if (fresh()) states();
    // The volumes of a group need no list of every player: the tile's own names those it plays together with.
    else if (plugin_->volumes && named()) states();
    else find();
    paint();
  }
  void on_state(JsonObjectConst data) override {
    shelf_->read(data);
    if (!players_.empty() && shelf_->count) {
      const Player was = players_[0];
      players_[0] = shelf_->players[0];
      keep(players_[0], was);
    }
    paint();
  }
  void on_tick(uint32_t) override {
    const uint32_t now = esphome::millis();
    if (asked_ && now - asked_at_ > ANSWER_MS) {
      asked_ = 0;
      if (step_ != STATES) fail("no_answer");
      else skip();
    }
    if (!asked_ && step_ == STATES) again();
    paint();
  }
  void on_theme() override { recolor(); }
  bool tap_repeats() override { return plugin_->volumes || ui::pager_step(pager_) != 0; }
  void on_bar_key(int) override {
    plugin_->volumes = !plugin_->volumes;
    page_ = turn_ = 0;
    held_ = nullptr;
    // Opened for the volumes alone, it has not asked yet which other players there are.
    if (!plugin_->volumes && !fresh() && step_ == STATES) find();
    paint();
  }

  void on_drag(const tessera::Drag &d) override {
    using D = tessera::Drag;
    for (int i = 0; i < count_; ++i) {
      if (row_[i].pad != d.part) continue;
      const int slot = page_ * count_ + i;
      held_ = nullptr;
      if (d.phase == D::LOST || !plugin_->volumes || slot >= shown()) return paint();
      const int wide = std::max(1, row_[i].wide()), to = std::clamp(d.at.x, 0, wide) * 100 / wide;
      ui::detent(d, to, 0, 100);
      if (d.phase == D::UP) return set(slots_[slot], to);
      held_ = d.part;
      row_[i].sound(to);
      return;
    }
  }

  void on_tap() override {
    if (const int step = ui::pager_step(pager_)) {
      page_ = std::clamp(page_ + step, 0, pages() - 1);
      return paint();
    }
    const tessera::Point at = tessera::tap_point();
    Player *now = shelf_->now();
    for (int i = 0; i < count_ && page_ * count_ + i < shown(); ++i) {
      if (!row_[i].hit(at)) continue;
      const int slot = slots_[page_ * count_ + i];
      if (plugin_->volumes) {
        for (int k = 0; k < 2; ++k)
          if (row_[i].keys[k].able && row_[i].keys[k].hit(at)) return set(slot, std::clamp(loud(slot) + (k ? 5 : -5), 0, 100));
        return;
      }
      Player &p = players_[slot];
      const bool other = !now || strcmp(p.entity, now->entity);
      if (other && row_[i].keys[0].hit(at)) {
        if (!row_[i].keys[0].able) return;
        JsonDocument d;
        d["source_player"] = now->entity;
        d["auto_play"] = true;
        if (tessera::action("music_assistant.transfer_queue", p.entity, d.as<JsonVariantConst>())) shelf_->choose(p);
      } else if (other && row_[i].keys[1].hit(at)) {
        if (row_[i].keys[1].able) group(*now, p);
      } else {
        shelf_->choose(p);
      }
      return paint();
    }
    if (failed_) {
      find();
      paint();
    }
  }

  void on_answer(JsonObjectConst m) override {
    if (!asked_ || (m["re"] | 0u) != asked_) return;
    asked_ = 0;
    const bool ok = m["ok"] | false;
    if (step_ == STATES) {
      if (ok) state(m["result"]);
      else skip();
      if (!asked_ && next_ < size()) ask();
      return paint();
    }
    if (!ok) {
      // The integration may have been set up anew: ask for its id again the next time.
      plugin_->entry[0] = 0;
      fail("no_answer");
    } else if (step_ == ENTRY) {
      if (!plugin_->take_entry(m)) fail("no_integration");
      else search(ENTITIES, "config_entry", plugin_->entry);
    } else {
      found(m["result"]);
    }
    paint();
  }

 private:
  enum Step : uint8_t { ENTRY, ENTITIES, DEVICES, STATES };

  int size() const { return static_cast<int>(players_.size()); }
  int shown() const { return static_cast<int>(slots_.size()); }
  int pages() const { return std::max(1, (shown() + count_ - 1) / count_); }

  // ---- what the rows show: players by their place in players_, or the whole group

  static constexpr int ALL = -1;

  bool member(const Player &p) const {
    const Player *now = shelf_->now();
    return now && (!strcmp(p.entity, now->entity) || together(*now, p));
  }
  // Whether `p` plays together with the player the tile works on: as a finger just asked, else as Home Assistant says. The
  // tile's own player names its whole group and is heard of at once, so it goes before the history, which is seconds old.
  bool together(const Player &now, const Player &p) const {
    if (p.joined_at && esphome::millis() - p.joined_at < TOUCHED_MS) return p.joined;
    return told(now, p);
  }
  bool told(const Player &now, const Player &p) const {
    return shelf_->beside() ? shelf_->mate(p.entity) : now.with(p);
  }
  // Once Home Assistant says what a finger asked, its word counts again.
  void settle() {
    const Player *now = shelf_->now();
    for (Player &p : players_)
      if (p.joined_at && (!now || told(*now, p) == p.joined || esphome::millis() - p.joined_at >= TOUCHED_MS)) p.joined_at = 0;
  }
  bool grouped() const {
    const Player *now = shelf_->now();
    bool some = now && now->band;
    for (const Player &p : players_) some |= now && strcmp(p.entity, now->entity) && together(*now, p);
    return some;
  }
  void slots() {
    slots_.clear();
    slots_.reserve(size() + 1);
    const Player *now = shelf_->now();
    const bool loud = plugin_->volumes;
    for (int i = 0; i < size(); ++i) {
      // A group that is a player itself is the first row, not one of its own players.
      if (loud && (!member(players_[i]) || (now && now->band && !strcmp(players_[i].entity, now->entity)))) continue;
      slots_.push_back(i);
    }
    if (loud && now && (now->band || slots_.size() > 1)) slots_.insert(slots_.begin(), ALL);
    page_ = std::min(page_, pages() - 1);
  }

  // ---- how loud they are

  bool has_volume(const Player &p) const { return p.state != Player::GONE && p.volume >= 0 && (p.guess || p.features & CAN_VOLUME); }
  // As Music Assistant counts it: a group is as loud as the loudest in it.
  int loud(int slot) const {
    if (slot != ALL) return has_volume(players_[slot]) ? players_[slot].volume : -1;
    const Player *now = shelf_->now();
    if (now && now->band) return now->volume;
    int most = -1;
    for (const Player &p : players_)
      if (member(p) && has_volume(p)) most = std::max(most, p.volume);
    return most;
  }
  // Whether the group can be moved: only once it is known how loud each of them is, or one would stay behind.
  bool known() const {
    if (next_ >= size()) return true;
    for (const Player &p : players_)
      if (member(p) && p.guess) return false;
    return shelf_->beside();
  }
  // The balance of a group holds until one of it is set by itself, here or elsewhere. A speaker may round by one.
  static void keep(Player &p, const Player &was) {
    p.balance = was.balance >= 0 && std::abs(p.volume - was.volume) <= 1 ? was.balance : -1;
  }
  void tell(Player &p, int to, bool send) {
    if (send && !tessera::wish(p.entity, tessera::Wish::VOLUME, std::to_string(to))) return;
    p.volume = to;
    p.touched = std::max<uint32_t>(1, esphome::millis());
    for (int i = 0; i < shelf_->count; ++i) {
      if (strcmp(shelf_->players[i].entity, p.entity)) continue;
      shelf_->players[i].volume = to;
      if (i) shelf_->players[i].touched = p.touched;
    }
  }
  void set(int slot, int to) {
    if (slot != ALL) {
      Player &p = players_[slot];
      if (p.muted && tessera::wish(p.entity, tessera::Wish::MUTED, "0")) p.muted = false;
      tell(p, to, true);
      p.balance = -1;
      return paint();
    }
    const Player *now = shelf_->now();
    if (!now) return;
    const bool band = now->band;
    const std::string self = now->entity;
    // All by the same share of the way to silence or to full, from where they stood when the group was first moved, as
    // Music Assistant does it: how they sound beside each other comes back after a turn to 0. It does that by itself for a
    // group it keeps as a player; of players put together by hand Home Assistant only sets one at a time.
    bool fresh = false;
    for (const Player &p : players_) fresh |= in(p, self) && p.balance < 0;
    int base = 0;
    for (Player &p : players_) {
      if (!in(p, self)) continue;
      if (fresh) p.balance = p.volume;
      base = std::max(base, p.balance);
    }
    if (band)
      for (Player &p : players_)
        if (self == p.entity) tell(p, to, true);
    for (Player &p : players_) {
      if (!in(p, self)) continue;
      const float from = p.balance;
      const int one = to >= base ? base >= 100 ? p.balance : lroundf(from + (100 - from) * (to - base) / (100 - base))
                                 : lroundf(from * to / base);
      if (one != p.volume) tell(p, std::clamp(one, 0, 100), !band);
    }
    paint();
  }
  // Whether the group's volume moves this player.
  bool in(const Player &p, const std::string &self) const {
    const Player *now = shelf_->now();
    return member(p) && has_volume(p) && !(now && now->band && self == p.entity);
  }

  // ---- which players there are

  bool fresh() const { return plugin_->roster_at && esphome::millis() - plugin_->roster_at < ROSTER_MS; }
  // Whether the tile's own player names all of the group, with ids that came whole.
  bool named() const {
    if (!shelf_->beside() || shelf_->mates.size() < 2) return false;
    for (const Id &id : shelf_->mates)
      if (strlen(id.text) >= WHOLE) return false;
    return true;
  }

  void find() {
    failed_ = false;
    plugin_->roster.clear();
    plugin_->roster_at = 0;
    devices_.clear();
    if (plugin_->entry[0]) return search(ENTITIES, "config_entry", plugin_->entry);
    step_ = ENTRY;
    sent(plugin_->ask_entry());
  }
  void search(Step step, const char *type, const char *id) {
    step_ = step;
    JsonDocument d;
    d["ask"] = "search/related";
    d["data"]["item_type"] = type;
    d["data"]["item_id"] = id;
    sent(tessera::send(plugin_, d.as<JsonObjectConst>()));
  }
  void sent(uint32_t id) {
    asked_ = id;
    asked_at_ = esphome::millis();
    if (!asked_) fail("no_answer");
  }
  void fail(const char *why) {
    asked_ = 0;
    failed_ = true;
    why_ = why;
  }

  void found(JsonObjectConst r) {
    if (step_ == ENTITIES && cut(r) && r["device"].size()) {
      // Too many entities for one answer, and any of them may be the one left out: ask device by device.
      for (JsonVariantConst id : r["device"].as<JsonArrayConst>()) {
        if (static_cast<int>(devices_.size()) >= MOST_PLAYERS) break;
        devices_.push_back(Id());
        copy(devices_.back().text, id | "");
      }
    } else {
      for (JsonVariantConst id : r["entity"].as<JsonArrayConst>()) add(id | "");
    }
    if (!devices_.empty()) {
      const Id device = devices_.back();
      devices_.pop_back();
      return search(DEVICES, "device", device.text);
    }
    auto &roster = plugin_->roster;
    std::sort(roster.begin(), roster.end(), [](const Id &a, const Id &b) { return strcmp(a.text, b.text) < 0; });
    plugin_->roster_at = std::max<uint32_t>(1, esphome::millis());
    states();
  }
  // The app shortens every list of an answer that is too long to one of these lengths.
  static bool cut(JsonObjectConst r) {
    size_t most = 0;
    for (JsonPairConst list : r) most = std::max(most, list.value().size());
    for (size_t n : {192, 96, 48, 24, 16, 12, 8, 4, 2, 1})
      if (most == n) return true;
    return false;
  }
  void add(const char *entity) {
    // A cut id names nothing.
    if (strncmp(entity, "media_player.", 13) || strlen(entity) >= WHOLE) return;
    auto &roster = plugin_->roster;
    if (static_cast<int>(roster.size()) >= MOST_PLAYERS) return;
    for (const Id &id : roster)
      if (!strcmp(id.text, entity)) return;
    roster.push_back(Id());
    copy(roster.back().text, entity);
  }

  // ---- how they are

  // The tile's own player, the one switched to, and those of the roster.
  void list() {
    players_.clear();
    players_.reserve(plugin_->roster.size() + shelf_->mates.size() + 2);
    for (int i = 0; i < shelf_->count; ++i) players_.push_back(shelf_->players[i]);
    // Those it plays together with come first, also before the list of all players is there.
    const size_t mates = shelf_->mates.size();
    for (size_t n = 0; n < mates + plugin_->roster.size(); ++n) {
      const Id &id = n < mates ? shelf_->mates[n] : plugin_->roster[n - mates];
      bool there = strlen(id.text) >= WHOLE;
      for (const Player &p : players_) there |= !strcmp(p.entity, id.text);
      if (there) continue;
      players_.push_back(Player());
      Player &p = players_.back();
      copy(p.entity, id.text);
      // Until its name comes: the id's words, "media_player.living_room" as "Living room".
      copy(p.name, id.text + 13);
      for (char *s = p.name; *s; ++s)
        if (*s == '_') *s = ' ';
      if (p.name[0] >= 'a' && p.name[0] <= 'z') p.name[0] -= 'a' - 'A';
      p.state = Player::IDLE;
      p.ours = p.guess = true;
      p.features = CAN_ALL;
    }
  }
  void states() {
    step_ = STATES;
    list();
    next_ = shelf_->count ? 1 : 0;
    if (next_ < size()) ask();
  }
  void ask() { about(next_); }
  void about(int player) {
    about_ = player;
    asked_ = plugin_->ask_state(players_[player].entity);
    asked_at_ = esphome::millis();
  }
  // Once a second: the rest of the first round, then the rows on the glass in turn.
  void again() {
    if (next_ < size()) return ask();
    const int first = page_ * count_, last = std::min(shown(), first + count_);
    for (int tries = first; tries < last; ++tries) {
      if (turn_ < first || turn_ >= last) turn_ = first;
      const int player = slots_[turn_++];
      // The tile's own comes by itself.
      if (player != ALL && !(player == 0 && shelf_->count)) return about(player);
    }
  }
  void state(JsonObjectConst r) {
    const int i = about_;
    if (i >= size()) return;
    Player &p = players_[i];
    plugin_->heard(r);
    const Player before = p;
    p.read(r);
    keep(p, before);
    if (!p.ours) {
      // A player of another integration that hangs on the same device.
      auto &roster = plugin_->roster;
      roster.erase(std::remove_if(roster.begin(), roster.end(), [&p](const Id &id) { return !strcmp(id.text, p.entity); }), roster.end());
      players_.erase(players_.begin() + i);
      if (i < next_) --next_;
      slots();
      return;
    }
    if (shelf_->count > 1 && !strcmp(shelf_->players[1].entity, p.entity)) {
      // The place in the track is not in this answer.
      const Player was = shelf_->players[1];
      shelf_->players[1] = p;
      if (!strcmp(was.title, p.title)) shelf_->players[1].position = was.position, shelf_->players[1].position_at = was.position_at;
    }
    skip();
  }
  void skip() {
    if (about_ == next_) ++next_;
  }

  // Let `p` play along with the player the tile works on, or no longer. It joins the first of the group: a player that
  // follows another one would leave it to start a group of its own.
  void group(const Player &now, Player &p) {
    const bool join = !together(now, p);
    if (join) {
      const char *lead = shelf_->beside() && shelf_->mates.size() > 1 ? shelf_->mates[0].text : now.several ? now.lead : "";
      JsonDocument d;
      d["group_members"].to<JsonArray>().add(p.entity);
      const bool follows = !now.band && lead[0] && strlen(lead) < WHOLE;
      if (!tessera::action("media_player.join", follows ? lead : now.entity, d.as<JsonVariantConst>())) return;
    } else if (!tessera::action("media_player.unjoin", p.entity)) {
      return;
    }
    p.joined = join;
    p.joined_at = std::max<uint32_t>(1, esphome::millis());
  }

  void paint() {
    settle();
    slots();
    const Player *now = shelf_->now();
    const bool loud_ones = plugin_->volumes;
    // The key is there while there is a group to set, and lit while the card shows it.
    tessera::set_bar_key(0, loud_ones || grouped() ? ICON_VOLUME : 0, loud_ones ? Tone::ACCENT : Tone::NORMAL);
    for (int i = 0; i < count_; ++i) {
      const int at = page_ * count_ + i;
      if (at >= shown()) {
        row_[i].there(false);
        continue;
      }
      if (loud_ones) {
        if (held_ && held_ == row_[i].pad) continue;
        const int slot = slots_[at], volume = loud(slot);
        const bool can = volume >= 0 && (slot != ALL || known());
        const Player *p = slot == ALL ? nullptr : &players_[slot];
        row_[i].volume(!p ? ICON_SPEAKERS : p->muted ? ICON_MUTED : ICON_SPEAKER,
                       !p ? plugin_->text("whole_group") : p->name[0] ? p->name : p->entity, volume, can);
        row_[i].keys[0].glyph(ICON_QUIETER);
        row_[i].keys[1].glyph(ICON_LOUDER);
        for (Key &key : row_[i].keys) key.set(false, can);
        continue;
      }
      row_[i].quiet();
      const Player &p = players_[slots_[at]];
      const bool active = now && !strcmp(p.entity, now->entity), with = now && !active && together(*now, p);
      const std::string line = p.guess                     ? ""
                               : p.state == Player::GONE   ? plugin_->text("unavailable")
                               : !p.ours                   ? plugin_->text("not_ma")
                               : p.state == Player::OFF    ? plugin_->text("off")
                               : p.state == Player::IDLE   ? plugin_->text("idle")
                               : p.state == Player::PAUSED ? plugin_->text("paused")
                               : p.title[0]                ? p.title
                                                           : plugin_->text("playing");
      row_[i].show(active ? ICON_CHECK : ICON_SPEAKER, p.name[0] ? p.name : p.entity, line, active);
      const bool there = p.state != Player::GONE && p.ours && now && now->ours;
      row_[i].keys[0].glyph(ICON_MOVE);
      row_[i].keys[0].set(false, there && now->state >= Player::PAUSED);
      row_[i].keys[1].glyph(with ? ICON_CHECK : ICON_PLUS);
      // One that plays along can always leave.
      row_[i].keys[1].set(with, there && (with || (now->features & CAN_GROUP && p.features & CAN_GROUP)));
    }
    const char *note = failed_ ? why_ : step_ != STATES ? "loading" : size() < 2 ? "one_speaker" : "";
    const bool said = *note && size() < 2 && !loud_ones;
    ui::set_text(note_, said ? plugin_->text(note) : "");
    ui::show(note_, said);
    ui::set_pages(pager_, page_, pages());
  }

  Step step_ = ENTRY;
  bool failed_ = false;
  const char *why_ = "";
  int page_ = 0, next_ = 0, turn_ = 0, about_ = 0;   // the page, the next of the first round, of the turns after it, asked for
  lv_obj_t *held_{};              // the volume a finger holds
  tessera::List<int> slots_;      // what the rows show, page after page
  uint32_t asked_ = 0, asked_at_ = 0;
  tessera::List<Player> players_;
  tessera::List<Id> devices_;
  lv_obj_t *pager_{};
};

void MusicAssistant::setup() {
  add_tile("player", [this]() { return new PlayerTile(this); });
  add_card("player", [this]() { return new PlayerCard(this); });
  add_card("library", [this]() { return new LibraryCard(this); }, true);
  add_card("queue", [this]() { return new QueueCard(this); });
  add_card("speakers", [this]() { return new SpeakersCard(this); });
}

}  // namespace esphome::music_assistant
