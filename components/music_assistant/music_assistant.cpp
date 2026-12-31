#include "music_assistant.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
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
constexpr uint32_t ICON_PLAY_NEXT = 0xF0411, ICON_RADIO = 0xF0439;

// What a player can do (Home Assistant's MediaPlayerEntityFeature).
constexpr uint32_t CAN_SEEK = 2, CAN_VOLUME = 4, CAN_PREVIOUS = 16, CAN_NEXT = 32, CAN_SHUFFLE = 32768,
                   CAN_REPEAT = 262144, CAN_GROUP = 524288;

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

constexpr const char *EXTRA[PLAYERS - 1] = {"player_2", "player_3", "player_4", "player_5"};
constexpr uint32_t ANSWER_MS = 12000;   // how long an answer may take
constexpr uint32_t SAID_MS = 4000;      // how long "Starting" stays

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
  // The player a person switched to stays while it is still one of the tile's.
  char was[ENTITY];
  copy(was, active < count ? players[active].entity : "");
  count = 0;
  active = 0;
  auto add = [this](const char *entity) -> int8_t {
    if (!entity || !*entity) return -1;
    for (int i = 0; i < count; ++i)
      if (!strcmp(players[i].entity, entity)) return -1;
    players[count] = Player();
    copy(players[count].entity, entity);
    return count++;
  };
  slot[0] = add(c.entity);
  for (int i = 1; i < PLAYERS; ++i) slot[i] = add(c.options[EXTRA[i - 1]] | "");
  for (int i = 0; i < count; ++i)
    if (!strcmp(players[i].entity, was)) active = i;
  copy(button, c.options["favorite"] | "");
  copy(order, c.options["order"] | "sort_name");
}

void Shelf::set(const char *entity) {
  if (count == 1 && !strcmp(players[0].entity, entity)) return;
  count = *entity ? 1 : 0;
  active = 0;
  slot[0] = count - 1;
  players[0] = Player();
  copy(players[0].entity, entity);
}

static Player::State state_of(const char *word) {
  if (!strcmp(word, "playing") || !strcmp(word, "buffering")) return Player::PLAYING;
  if (!strcmp(word, "paused")) return Player::PAUSED;
  if (!strcmp(word, "off") || !strcmp(word, "standby")) return Player::OFF;
  if (!*word || !strcmp(word, "unavailable") || !strcmp(word, "unknown")) return Player::GONE;
  return Player::IDLE;
}

void Shelf::read(JsonObjectConst data) {
  for (int o = 0; o < PLAYERS; ++o) {
    if (slot[o] < 0) continue;
    JsonObjectConst e = o ? data["entities"][EXTRA[o - 1]].as<JsonObjectConst>() : data;
    if (e["state"].isNull()) continue;
    Player &p = players[slot[o]];
    JsonObjectConst a = e["attributes"];
    p.state = state_of(e["state"] | "");
    copy(p.name, e["name"] | p.entity);
    copy(p.title, a["media_title"] | "");
    copy(p.artist, a["media_artist"] | "");
    p.duration = static_cast<int32_t>(a["media_duration"] | 0.0f);
    p.position = static_cast<int32_t>(a["media_position"] | 0.0f);
    p.position_at = a["media_position_updated_at"] | 0u;
    p.volume = a["volume_level"].isNull() ? -1 : static_cast<int>(lroundf((a["volume_level"] | 0.0f) * 100));
    p.muted = a["is_volume_muted"] | false;
    p.shuffle = a["shuffle"] | false;
    const char *repeat = a["repeat"] | "off";
    p.repeat = !strcmp(repeat, "all") ? 'a' : !strcmp(repeat, "one") ? '1' : 'o';
    p.features = a["supported_features"] | 0u;
    p.ours = !a["mass_player_type"].isNull();
    p.group = 0;
    for (JsonVariantConst member : a["group_members"].as<JsonArrayConst>()) {
      // An id longer than a text may be comes cut: its start tells the players of one tile apart.
      const std::string id = member | "";
      for (int i = 0; i < count; ++i) {
        const size_t whole = strlen(players[i].entity);
        const bool same = whole <= 44 ? id == players[i].entity : id.size() >= 44 && !strncmp(id.c_str(), players[i].entity, 44);
        if (same) p.group |= 1 << i;
      }
    }
  }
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

void MusicAssistant::open(const char *card, const Shelf &shelf, bool from) {
  from_player = from;
  tessera::open_card(plugin_id(), card, shelf.count ? shelf.players[0].entity : "", shelf.tile, text(card));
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
    return false;
  }
  bool repeats(tessera::Point at) const { return keys_[QUIETER].hit(at) || keys_[LOUDER].hit(at); }

  void drag(const tessera::Drag &d) {
    using D = tessera::Drag;
    const Player *p = shelf_->now();
    if (!p || d.phase == D::LOST) {
      held_ = nullptr;
      return paint(tessera::epoch());
    }
    const bool volume = d.part == volume_pad_;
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
      if (p->muted) tessera::wish(p->entity, tessera::Wish::MUTED, "0");
      tessera::wish(p->entity, tessera::Wish::VOLUME, std::to_string(to));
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

  // The cover of what plays. The app gives a plugin the cover of the tile's own player alone, so another player shows the
  // icon. `cover:` is one address whatever plays, and the screen asks only for a picture it does not have: every new
  // track makes the place up to three pixels smaller than the last one's, so it is another picture.
  void cover(const Player *p, bool media) {
    if (!art_) return;
    const bool own = media && shelf_->active == 0 && shelf_->slot[0] == 0;
    if (own) {
      uint32_t track = 2166136261u;
      for (const char *t : {p->title, p->artist})
        for (; *t; ++t) track = (track ^ static_cast<uint8_t>(*t)) * 16777619u;
      if (track != track_) {
        track_ = track;
        turn_ = (turn_ + 1 + track % 15) % 16;
        lv_obj_set_size(art_, side_ - turn_ % 4, side_ - turn_ / 4);
      }
      ui::set_picture(art_, std::string("cover:") + p->entity);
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

  void press(Act a) {
    if (!able(a)) return;
    const Player *p = shelf_->now();
    switch (a) {
      case PREVIOUS: tessera::action("media_player.media_previous_track", p->entity); break;
      case NEXT: tessera::action("media_player.media_next_track", p->entity); break;
      case PLAY: tessera::wish(p->entity, tessera::Wish::PLAYING, p->state == Player::PLAYING ? "0" : "1"); break;
      case SHUFFLE: tessera::wish(p->entity, tessera::Wish::SHUFFLE, p->shuffle ? "0" : "1"); break;
      case REPEAT:
        tessera::wish(p->entity, tessera::Wish::REPEAT, p->repeat == 'o' ? "all" : p->repeat == 'a' ? "one" : "off");
        break;
      case QUIETER:
      case LOUDER:
        if (p->muted) tessera::wish(p->entity, tessera::Wish::MUTED, "0");
        else tessera::wish(p->entity, tessera::Wish::VOLUME, std::to_string(std::clamp(p->volume + (a == LOUDER ? 5 : -5), 0, 100)));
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
  void on_tick(uint32_t epoch) override { face_.paint(epoch); }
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
  void on_tick(uint32_t epoch) override { face_.paint(epoch); }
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
  void there(bool on) const {
    ui::show(block, on);
    for (int i = 0; i < keyed; ++i) ui::show(keys[i].block, on);
  }
  void theme() const {
    ui::set_fill(block, Tone::NORMAL, theme::CARD);
    ui::set_color(icon, theme::MUTED);
    ui::set_color(name, theme::INK);
    ui::set_color(line, theme::MUTED);
    for (int i = 0; i < keyed; ++i) keys[i].paint();
  }
  bool hit(tessera::Point p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }

 private:
  int left_ = 0, room_ = 0;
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
    if (!plugin_->entry[0]) {
      // Of several servers the first one that runs.
      const char *found = "";
      for (JsonObjectConst e : m["result"].as<JsonArrayConst>()) {
        const bool runs = !strcmp(e["state"] | "", "loaded");
        if (runs || !*found) found = e["entry_id"] | "";
        if (runs) break;
      }
      copy(plugin_->entry, found);
      if (!plugin_->entry[0]) return fail("no_integration");
      return ask();
    }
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
    JsonDocument d;
    if (!plugin_->entry[0]) {
      d["ask"] = "config_entries/get";
      d["data"]["domain"] = "music_assistant";
    } else {
      wanted_ = std::min(ASK, count_ + 1 - have_);
      d["ask"] = "call_service:music_assistant.get_library";
      JsonObject data = d["data"].to<JsonObject>();
      data["config_entry_id"] = plugin_->entry;
      data["media_type"] = KINDS[plugin_->kind].type;
      data["limit"] = wanted_;
      data["offset"] = page_ * count_ + have_;
      data["order_by"] = shelf_->order[0] ? shelf_->order : "sort_name";
      if (plugin_->favorites) data["favorite"] = true;
    }
    asked_ = tessera::send(plugin_, d.as<JsonObjectConst>());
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
  static constexpr int ASK = 10;   // items an answer holds (the manifest's `answers`)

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

// The tile's players. A tap on one makes it the player the tile works on; its first key moves the music there, its second
// lets it play along with the player of the tile, or no longer.
class SpeakersCard : public ListCard {
 public:
  using ListCard::ListCard;
  void open(const tessera::CardContext &c) override {
    begin(c);
    const int note = shelf_->count > 1 ? 0 : 3 * ui::line_height(Font::BODY_LARGE);
    rows(c.parent, ui::px(4), c.height - ui::px(8), PLAYERS, ICON_MOVE, ICON_PLUS);
    if (note) lv_obj_set_y(note_, row_[0].y + row_[0].h + ui::px(12));
    paint();
  }
  void on_state(JsonObjectConst data) override {
    shelf_->read(data);
    paint();
  }
  void on_theme() override { recolor(); }
  void on_tap() override {
    const tessera::Point at = tessera::tap_point();
    const Player *now = shelf_->now();
    for (int i = 0; i < std::min(count_, shelf_->count); ++i) {
      if (!row_[i].hit(at)) continue;
      const Player &p = shelf_->players[i];
      const bool other = i != shelf_->active;
      if (other && row_[i].keys[0].hit(at)) {
        if (!row_[i].keys[0].able) return;
        JsonDocument d;
        d["source_player"] = now->entity;
        d["auto_play"] = true;
        if (tessera::action("music_assistant.transfer_queue", p.entity, d.as<JsonVariantConst>())) shelf_->active = i;
      } else if (other && row_[i].keys[1].hit(at)) {
        if (!row_[i].keys[1].able) return;
        if (now->group >> i & 1) {
          tessera::action("media_player.unjoin", p.entity);
        } else {
          JsonDocument d;
          d["group_members"].to<JsonArray>().add(p.entity);
          tessera::action("media_player.join", now->entity, d.as<JsonVariantConst>());
        }
      } else {
        shelf_->active = i;
      }
      return paint();
    }
  }

 private:
  void paint() {
    const Player *now = shelf_->now();
    for (int i = 0; i < count_; ++i) {
      if (i >= shelf_->count) {
        row_[i].there(false);
        continue;
      }
      const Player &p = shelf_->players[i];
      const bool active = i == shelf_->active, with = now->group >> i & 1;
      std::string line = p.state == Player::GONE     ? plugin_->text("unavailable")
                         : !p.ours                   ? plugin_->text("not_ma")
                         : p.state == Player::OFF    ? plugin_->text("off")
                         : p.state == Player::IDLE   ? plugin_->text("idle")
                         : p.state == Player::PAUSED ? plugin_->text("paused")
                         : p.title[0]                ? p.title
                                                     : plugin_->text("playing");
      row_[i].show(active ? ICON_CHECK : ICON_SPEAKER, p.name[0] ? p.name : p.entity, line, active);
      const bool there = p.state != Player::GONE && p.ours && now->ours;
      row_[i].keys[0].set(false, there && now->state >= Player::PAUSED);
      row_[i].keys[1].glyph(with ? ICON_CHECK : ICON_PLUS);
      row_[i].keys[1].set(with, there && (now->features & CAN_GROUP) && (p.features & CAN_GROUP));
    }
    ui::set_text(note_, shelf_->count > 1 ? "" : plugin_->text("one_speaker"));
    ui::show(note_, shelf_->count <= 1);
  }
};

void MusicAssistant::setup() {
  add_tile("player", [this]() { return new PlayerTile(this); });
  add_card("player", [this]() { return new PlayerCard(this); });
  add_card("library", [this]() { return new LibraryCard(this); }, true);
  add_card("queue", [this]() { return new QueueCard(this); });
  add_card("speakers", [this]() { return new SpeakersCard(this); });
}

}  // namespace esphome::music_assistant
