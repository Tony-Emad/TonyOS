// Games: Snake, 2048, Tic-Tac-Toe, Breakout and Unblock. Swipes and drags on
// the board stay on it (they don't reach the page's swipe-back). Best scores
// and finished levels are saved.
#include "apps/apps.h"
#include "apps/games_kit.h"
#include "config.h"
#include "core/settings.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "hal/hal.h"

#include <array>
#include <cmath>
#include <deque>
#include <string>
#include <vector>

namespace gamekit {

std::string best_key(const char* game) { return std::string("best_") + game; }
int best(const char* game) { return settings::get_int(best_key(game).c_str(), 0); }
void save_best(const char* game, int score) {
    if (score > best(game)) settings::set_int(best_key(game).c_str(), score);
}

lv_obj_t* board_box(lv_obj_t* c, int size) {
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);  // centered board
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);  // a vertical swipe must reach the board, not scroll the page
    lv_obj_t* b = ui::box(c);
    lv_obj_set_size(b, size, size);
    lv_obj_set_style_bg_color(b, theme::p().surface, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    return b;
}

lv_dir_t swipe() { return lv_indev_get_gesture_dir(lv_indev_active()); }

} // namespace gamekit

namespace {
using namespace gamekit;

// ---------- Snake ----------

constexpr int SN = 15;       // cells per side
constexpr int SN_CELL = 21;  // px
constexpr int SN_PAD = 4;

struct Snake {
    std::deque<std::pair<int, int>> body;  // head first
    int dx = 1, dy = 0, next_dx = 1, next_dy = 0;
    std::pair<int, int> food;
    int score = 0;
    bool over = false, started = false;
    lv_obj_t* board;
    lv_obj_t* info;
    lv_timer_t* timer;
};

void snake_food(Snake* s) {
    while (true) {
        std::pair<int, int> f{(int)(hal::random32() % SN), (int)(hal::random32() % SN)};
        bool hit = false;
        for (auto& b : s->body) hit |= b == f;
        if (!hit) {
            s->food = f;
            return;
        }
    }
}

void snake_reset(Snake* s) {
    s->body = {{7, 7}, {6, 7}, {5, 7}};
    s->dx = s->next_dx = 1;
    s->dy = s->next_dy = 0;
    s->score = 0;
    s->over = false;
    s->started = false;
    snake_food(s);
    lv_timer_set_period(s->timer, 180);
    lv_label_set_text_fmt(s->info, "Swipe to start  -  Best %d", best("snake"));
    lv_obj_invalidate(s->board);
}

void snake_step(lv_timer_t* t) {
    auto* s = (Snake*)lv_timer_get_user_data(t);
    if (s->over || !s->started) return;
    s->dx = s->next_dx;
    s->dy = s->next_dy;
    auto head = s->body.front();
    head.first += s->dx;
    head.second += s->dy;
    bool dead = head.first < 0 || head.first >= SN || head.second < 0 || head.second >= SN;
    for (size_t i = 0; !dead && i + 1 < s->body.size(); i++) dead = s->body[i] == head;  // tail moves away
    if (dead) {
        s->over = true;
        save_best("snake", s->score);
        lv_label_set_text_fmt(s->info, "Game over: %d  -  Tap to play again", s->score);
        return;
    }
    s->body.push_front(head);
    if (head == s->food) {
        s->score++;
        snake_food(s);
        lv_timer_set_period(t, LV_MAX(80, 180 - s->score * 4));  // faster as it grows
    } else {
        s->body.pop_back();
    }
    lv_label_set_text_fmt(s->info, "Score %d  -  Best %d", s->score, LV_MAX(s->score, best("snake")));
    lv_display_trigger_activity(nullptr);  // no auto sleep mid-game
    lv_obj_invalidate(s->board);
}

void snake_draw(lv_event_t* e) {
    auto* s = (Snake*)lv_event_get_user_data(e);
    auto& p = theme::p();
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(s->board, &a);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = 6;
    auto cell = [&](int x, int y, lv_color_t col) {
        d.bg_color = col;
        lv_area_t r = {a.x1 + SN_PAD + x * SN_CELL + 1, a.y1 + SN_PAD + y * SN_CELL + 1,
                       a.x1 + SN_PAD + (x + 1) * SN_CELL - 2, a.y1 + SN_PAD + (y + 1) * SN_CELL - 2};
        lv_draw_rect(layer, &d, &r);
    };
    cell(s->food.first, s->food.second, lv_color_hex(0xE5484D));
    for (size_t i = 0; i < s->body.size(); i++)
        cell(s->body[i].first, s->body[i].second, i == 0 ? p.accent : p.accent_container);
}

// ---------- 2048 ----------

constexpr int G = 4;
constexpr int G_GAP = 8;
constexpr int G_TILE = 72;

struct Game2048 {
    std::array<std::array<int, G>, G> v{};
    int score = 0;
    bool over = false;
    lv_obj_t* tiles[G][G];
    lv_obj_t* labels[G][G];
    lv_obj_t* info;
};

void g_spawn(Game2048* g) {
    int empty = 0;
    for (auto& r : g->v) for (int x : r) empty += x == 0;
    if (!empty) return;
    int pick = hal::random32() % empty;
    for (auto& r : g->v)
        for (int& x : r)
            if (x == 0 && pick-- == 0) x = hal::random32() % 10 == 0 ? 4 : 2;
}

uint32_t g_color(int v) {
    switch (v) {
    case 2: return 0xEEE4DA; case 4: return 0xEDE0C8; case 8: return 0xF2B179; case 16: return 0xF59563;
    case 32: return 0xF67C5F; case 64: return 0xF65E3B; case 128: return 0xEDCF72; case 256: return 0xEDCC61;
    case 512: return 0xEDC850; case 1024: return 0xEDC53F; default: return 0xEDC22E;
    }
}

void g_paint(Game2048* g) {
    auto& p = theme::p();
    for (int y = 0; y < G; y++) {
        for (int x = 0; x < G; x++) {
            int v = g->v[y][x];
            lv_obj_set_style_bg_color(g->tiles[y][x], v ? lv_color_hex(g_color(v)) : p.surface3, 0);
            lv_obj_set_style_text_color(g->labels[y][x], lv_color_hex(v <= 4 ? 0x776E65 : 0xFFFFFF), 0);
            lv_label_set_text(g->labels[y][x], v ? std::to_string(v).c_str() : "");
            lv_obj_set_style_text_font(g->labels[y][x], v >= 1024 ? FONT_TITLE : FONT_DISPLAY, 0);
        }
    }
    if (g->over) lv_label_set_text_fmt(g->info, "No moves left: %d  -  Tap to play again", g->score);
    else lv_label_set_text_fmt(g->info, "Score %d  -  Best %d", g->score, LV_MAX(g->score, best("2048")));
}

// Slides one line towards index 0 and merges pairs once
bool g_line(std::array<int*, G> line, int& score) {
    int out[G] = {0}, n = 0;
    bool merged = false;
    for (int i = 0; i < G; i++) {
        int v = *line[i];
        if (!v) continue;
        if (n > 0 && out[n - 1] == v && !merged) {
            out[n - 1] *= 2;
            score += out[n - 1];
            merged = true;
        } else {
            out[n++] = v;
            merged = false;
        }
    }
    bool moved = false;
    for (int i = 0; i < G; i++) {
        moved |= *line[i] != out[i];
        *line[i] = out[i];
    }
    return moved;
}

bool g_move(Game2048* g, lv_dir_t d) {
    bool moved = false;
    for (int k = 0; k < G; k++) {
        std::array<int*, G> line;
        for (int i = 0; i < G; i++) {
            if (d == LV_DIR_LEFT) line[i] = &g->v[k][i];
            else if (d == LV_DIR_RIGHT) line[i] = &g->v[k][G - 1 - i];
            else if (d == LV_DIR_TOP) line[i] = &g->v[i][k];
            else line[i] = &g->v[G - 1 - i][k];
        }
        moved |= g_line(line, g->score);
    }
    return moved;
}

bool g_stuck(const Game2048* g) {
    for (int y = 0; y < G; y++)
        for (int x = 0; x < G; x++) {
            int v = g->v[y][x];
            if (!v || (x + 1 < G && g->v[y][x + 1] == v) || (y + 1 < G && g->v[y + 1][x] == v)) return false;
        }
    return true;
}

void g_reset(Game2048* g) {
    g->v = {};
    g->score = 0;
    g->over = false;
    g_spawn(g);
    g_spawn(g);
    g_paint(g);
}

// ---------- Tic-Tac-Toe ----------

struct Ttt {
    char cell[9];
    bool done = false;
    lv_obj_t* buttons[9];
    lv_obj_t* info;
};

const int LINES[8][3] = {{0, 1, 2}, {3, 4, 5}, {6, 7, 8}, {0, 3, 6}, {1, 4, 7}, {2, 5, 8}, {0, 4, 8}, {2, 4, 6}};

char winner(const char* c) {
    for (auto& l : LINES)
        if (c[l[0]] != ' ' && c[l[0]] == c[l[1]] && c[l[1]] == c[l[2]]) return c[l[0]];
    for (int i = 0; i < 9; i++) if (c[i] == ' ') return 0;
    return 'D';  // draw
}

// Best score for `turn` to move (+1 O wins, -1 X wins)
int minimax(char* c, bool o_turn) {
    char w = winner(c);
    if (w == 'O') return 1;
    if (w == 'X') return -1;
    if (w == 'D') return 0;
    int best_v = o_turn ? -2 : 2;
    for (int i = 0; i < 9; i++) {
        if (c[i] != ' ') continue;
        c[i] = o_turn ? 'O' : 'X';
        int v = minimax(c, !o_turn);
        c[i] = ' ';
        best_v = o_turn ? LV_MAX(best_v, v) : LV_MIN(best_v, v);
    }
    return best_v;
}

int ai_move(char* c) {
    // Mostly perfect, sometimes a random move so it can be beaten
    std::vector<int> free;
    for (int i = 0; i < 9; i++) if (c[i] == ' ') free.push_back(i);
    if (free.empty()) return -1;
    if (hal::random32() % 4 == 0) return free[hal::random32() % free.size()];
    int pick = free[0], best_v = -2;
    for (int i : free) {
        c[i] = 'O';
        int v = minimax(c, false);
        c[i] = ' ';
        if (v > best_v) best_v = v, pick = i;
    }
    return pick;
}

void ttt_paint(Ttt* t) {
    auto& p = theme::p();
    for (int i = 0; i < 9; i++) {
        lv_obj_t* l = lv_obj_get_child(t->buttons[i], 0);
        lv_label_set_text(l, t->cell[i] == ' ' ? "" : t->cell[i] == 'X' ? "X" : "O");
        lv_obj_set_style_text_color(l, t->cell[i] == 'X' ? p.accent : lv_color_hex(0xE5484D), 0);
    }
}

void ttt_end(Ttt* t, char w) {
    t->done = true;
    if (w == 'X') {
        settings::set_int(best_key("ttt").c_str(), best("ttt") + 1);
        lv_label_set_text_fmt(t->info, "You win! (%d wins)  -  Tap to play again", best("ttt"));
    } else {
        lv_label_set_text(t->info, w == 'O' ? "TonyOS wins  -  Tap to play again" : "Draw  -  Tap to play again");
    }
}

void ttt_reset(Ttt* t) {
    for (char& ch : t->cell) ch = ' ';
    t->done = false;
    ttt_paint(t);
    lv_label_set_text_fmt(t->info, "You're X. Wins so far: %d", best("ttt"));
}

lv_obj_t* info_label(lv_obj_t* c) {
    lv_obj_t* l = ui::label(c, "", theme::p().text_dim, FONT_BODY);
    return l;
}

} // namespace

// ---------- Levels (Breakout, Unblock, the retro games) ----------
// best_<game> is the number of levels finished: the next one is unlocked.

namespace gamekit {

int unlocked(const char* game, int count) { return LV_MIN(best(game) + 1, count); }

lv_obj_t* bar_button(lv_obj_t* bar, const char* icon, std::function<void()> fn) {
    auto& p = theme::p();
    lv_obj_t* b = lv_button_create(bar);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 40, 40);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, p.surface3, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_opa(b, LV_OPA_30, LV_STATE_DISABLED);
    lv_obj_center(ui::label(b, icon, p.text, FONT_ICON));
    ui::on_click(b, std::move(fn));
    return b;
}

// "<  Level 3/10 - ...  >  restart" above the board. `step` gets -1 / +1.
LevelBar level_bar(lv_obj_t* c, std::function<void(int)> step, std::function<void()> restart) {
    lv_obj_t* bar = ui::box(c);
    lv_obj_set_size(bar, lv_pct(100), 40);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    LevelBar b;
    b.prev = bar_button(bar, ICON_CHEVRON_RIGHT, [step] { step(-1); });
    lv_obj_t* left = lv_obj_get_child(b.prev, 0);  // there's no left chevron glyph: turn the right one
    lv_obj_set_style_transform_pivot_x(left, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(left, lv_pct(50), 0);
    lv_obj_set_style_transform_rotation(left, 1800, 0);
    b.info = ui::label(bar, "", theme::p().text_dim, FONT_BODY);
    lv_obj_set_flex_grow(b.info, 1);
    lv_obj_set_style_text_align(b.info, LV_TEXT_ALIGN_CENTER, 0);
    b.next = bar_button(bar, ICON_CHEVRON_RIGHT, [step] { step(1); });
    bar_button(bar, ICON_RESTART_ALT, std::move(restart));
    return b;
}

void bar_update(const LevelBar& b, const char* game, int level, int count) {
    lv_obj_set_state(b.prev, LV_STATE_DISABLED, level == 0);
    lv_obj_set_state(b.next, LV_STATE_DISABLED, level + 1 >= unlocked(game, count));
}

} // namespace gamekit

namespace {

// ---------- Breakout ----------

constexpr int BK = 312;  // board size, px
constexpr int BK_COLS = 8, BK_ROWS = 6;
constexpr int BK_X0 = 8, BK_Y0 = 36;   // first brick
constexpr int BK_CW = 37, BK_CH = 18;  // brick cell (brick + gap)
constexpr int BK_GAP = 3;
constexpr int BK_PW = 64, BK_PH = 10;  // paddle
constexpr int BK_PY = BK - 28;         // paddle top
constexpr int BK_R = 6;                // ball radius
constexpr int BK_TICK = 20;            // ms
constexpr int BK_LIVES = 3;

// Rows top to bottom: '1'-'3' = hits to break, '.' = empty
const char* const BK_LEVELS[] = {
    "........" "11111111" "11111111" "11111111" "........" "........",
    "...11..." "..1111.." ".111111." "11111111" "........" "........",
    "22222222" "11111111" "11111111" "11111111" "........" "........",
    "2.2.2.2." ".1.1.1.1" "2.2.2.2." ".1.1.1.1" "2.2.2.2." "........",
    "22222222" "2......2" "2.1111.2" "2.1111.2" "2......2" "22222222",
    "...33..." "..2222.." ".211112." ".211112." "..2222.." "...33...",
    "1.2.2.1." "1.2.2.1." "1.3.3.1." "1.2.2.1." "1.2.2.1." "........",
    "..2..2.." "...22..." "..3333.." ".23.32.2" "22222222" "2.2..2.2",
    "33333333" "22222222" "22222222" "11111111" "11111111" "........",
    "33333333" "32222223" "32111123" "32111123" "32222223" "33333333",
};
constexpr int BK_COUNT = sizeof(BK_LEVELS) / sizeof(BK_LEVELS[0]);

struct Breakout {
    char hits[BK_ROWS * BK_COLS];  // hits left per brick, 0 = gone
    int level = 0, lives = BK_LIVES, left = 0;
    float bx, by, vx = 0, vy = 0;  // ball center and speed (px per tick)
    int px = BK / 2;               // paddle center
    bool launched = false, over = false, cleared = false;
    lv_obj_t* board;
    LevelBar bar;
    lv_timer_t* timer;
};

float bk_speed(const Breakout* g) { return LV_MIN(3.6f + g->level * 0.25f, 6.0f); }

void bk_invalidate(Breakout* g, int x1, int y1, int x2, int y2) {
    lv_area_t a;
    lv_obj_get_coords(g->board, &a);
    lv_area_t r = {a.x1 + x1, a.y1 + y1, a.x1 + x2, a.y1 + y2};
    lv_obj_invalidate_area(g->board, &r);
}

void bk_invalidate_ball(Breakout* g) {
    bk_invalidate(g, (int)g->bx - BK_R - 1, (int)g->by - BK_R - 1, (int)g->bx + BK_R + 1, (int)g->by + BK_R + 1);
}

void bk_info(Breakout* g) {
    if (g->over) lv_label_set_text(g->bar.info, "Game over  -  Tap to retry");
    else if (g->cleared && g->level + 1 >= BK_COUNT) lv_label_set_text(g->bar.info, "You cleared every level!");
    else if (g->cleared) lv_label_set_text(g->bar.info, "Cleared!  -  Tap for next");
    else if (!g->launched) lv_label_set_text_fmt(g->bar.info, "Level %d/%d  -  Tap to launch", g->level + 1, BK_COUNT);
    else lv_label_set_text_fmt(g->bar.info, "Level %d/%d  -  Lives %d", g->level + 1, BK_COUNT, g->lives);
    bar_update(g->bar, "breakout", g->level, BK_COUNT);
}

void bk_serve(Breakout* g) {  // ball back on the paddle
    g->launched = false;
    g->bx = g->px;
    g->by = BK_PY - BK_R - 1;
}

void bk_load(Breakout* g, int level) {
    g->level = level;
    g->lives = BK_LIVES;
    g->left = 0;
    g->over = g->cleared = false;
    for (int i = 0; i < BK_ROWS * BK_COLS; i++) {
        char ch = BK_LEVELS[level][i];
        g->hits[i] = ch >= '1' && ch <= '3' ? ch - '0' : 0;
        g->left += g->hits[i] > 0;
    }
    g->px = BK / 2;
    bk_serve(g);
    bk_info(g);
    lv_obj_invalidate(g->board);
}

void bk_lose_ball(Breakout* g) {
    bk_invalidate_ball(g);
    if (--g->lives <= 0) {
        g->over = true;
    } else {
        bk_serve(g);
        bk_invalidate_ball(g);
    }
    bk_info(g);
}

// Breaks into the first brick the ball touches; true if it hit one
bool bk_bricks(Breakout* g) {
    int c1 = LV_MAX(0, (int)(g->bx - BK_R - BK_X0) / BK_CW), c2 = LV_MIN(BK_COLS - 1, (int)(g->bx + BK_R - BK_X0) / BK_CW);
    int r1 = LV_MAX(0, (int)(g->by - BK_R - BK_Y0) / BK_CH), r2 = LV_MIN(BK_ROWS - 1, (int)(g->by + BK_R - BK_Y0) / BK_CH);
    if (g->by + BK_R < BK_Y0 || g->by - BK_R > BK_Y0 + BK_ROWS * BK_CH) return false;
    for (int r = r1; r <= r2; r++)
        for (int c = c1; c <= c2; c++) {
            char& h = g->hits[r * BK_COLS + c];
            if (!h) continue;
            float x1 = BK_X0 + c * BK_CW, x2 = x1 + BK_CW - BK_GAP, y1 = BK_Y0 + r * BK_CH, y2 = y1 + BK_CH - BK_GAP;
            if (g->bx + BK_R < x1 || g->bx - BK_R > x2 || g->by + BK_R < y1 || g->by - BK_R > y2) continue;
            // Bounce off the side it went in the least
            float ox = LV_MIN(g->bx + BK_R - x1, x2 - (g->bx - BK_R));
            float oy = LV_MIN(g->by + BK_R - y1, y2 - (g->by - BK_R));
            if (ox < oy) g->vx = g->bx < (x1 + x2) / 2 ? -fabsf(g->vx) : fabsf(g->vx);
            else g->vy = g->by < (y1 + y2) / 2 ? -fabsf(g->vy) : fabsf(g->vy);
            if (--h == 0) g->left--;
            bk_invalidate(g, (int)x1, (int)y1, (int)x2, (int)y2);
            return true;
        }
    return false;
}

// Moves the ball a small step; false once it's lost or the level is cleared
bool bk_move(Breakout* g, float dx, float dy) {
    g->bx += dx;
    g->by += dy;
    if (g->bx < BK_R) g->bx = BK_R, g->vx = fabsf(g->vx);
    if (g->bx > BK - BK_R) g->bx = BK - BK_R, g->vx = -fabsf(g->vx);
    if (g->by < BK_R) g->by = BK_R, g->vy = fabsf(g->vy);
    if (g->vy > 0 && g->by + BK_R >= BK_PY && g->by - BK_R <= BK_PY + BK_PH &&
        fabsf(g->bx - g->px) <= BK_PW / 2 + BK_R) {
        // Where it lands on the paddle sets the angle: up to 60 degrees at the ends
        float rel = LV_CLAMP(-1.0f, (g->bx - g->px) / (BK_PW / 2 + BK_R), 1.0f);
        float sp = bk_speed(g);
        g->vx = sp * sinf(rel * 1.05f);
        g->vy = -sp * cosf(rel * 1.05f);
        g->by = BK_PY - BK_R;
    }
    if (g->by - BK_R > BK) {
        bk_lose_ball(g);
        return false;
    }
    if (bk_bricks(g) && g->left == 0) {
        g->cleared = true;
        save_best("breakout", g->level + 1);
        bk_info(g);
        return false;
    }
    return true;
}

void bk_step(lv_timer_t* t) {
    auto* g = (Breakout*)lv_timer_get_user_data(t);
    if (!g->launched || g->over || g->cleared) return;
    bk_invalidate_ball(g);
    for (int i = 0; i < 3; i++)  // small steps so the ball can't skip through a brick
        if (!bk_move(g, g->vx / 3, g->vy / 3)) break;
    if (g->launched && !g->over) bk_invalidate_ball(g);
    lv_display_trigger_activity(nullptr);  // no auto sleep mid-game
}

void bk_draw(lv_event_t* e) {
    auto* g = (Breakout*)lv_event_get_user_data(e);
    auto& p = theme::p();
    static const uint32_t ROW_COLORS[BK_ROWS] = {0xE5484D, 0xF76B15, 0xFFB224, 0x46A758, 0x0090FF, 0x8E4EC6};
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(g->board, &a);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = 4;
    for (int r = 0; r < BK_ROWS; r++)
        for (int c = 0; c < BK_COLS; c++) {
            int h = g->hits[r * BK_COLS + c];
            if (!h) continue;
            d.bg_color = lv_color_darken(lv_color_hex(ROW_COLORS[r]), (h - 1) * 70);  // darker = more hits
            lv_area_t b = {a.x1 + BK_X0 + c * BK_CW, a.y1 + BK_Y0 + r * BK_CH,
                           a.x1 + BK_X0 + (c + 1) * BK_CW - BK_GAP, a.y1 + BK_Y0 + (r + 1) * BK_CH - BK_GAP};
            lv_draw_rect(layer, &d, &b);
        }
    d.radius = BK_PH / 2;
    d.bg_color = p.accent;
    lv_area_t pad = {a.x1 + g->px - BK_PW / 2, a.y1 + BK_PY, a.x1 + g->px + BK_PW / 2, a.y1 + BK_PY + BK_PH};
    lv_draw_rect(layer, &d, &pad);
    if (g->over) return;
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = p.text;
    lv_area_t ball = {a.x1 + (int)g->bx - BK_R, a.y1 + (int)g->by - BK_R, a.x1 + (int)g->bx + BK_R, a.y1 + (int)g->by + BK_R};
    lv_draw_rect(layer, &d, &ball);
}

// ---------- Unblock ----------

constexpr int UB = 6;        // cells per side
constexpr int UB_CELL = 50;  // px
constexpr int UB_PAD = 6;

// Rows top to bottom: 'A' is the red block (third row, slides out on the
// right), other letters are blocks, 'o' is empty. `par` is the fewest moves
// (sliding one block any distance is one move); every level is checked solvable.
struct UbLevel {
    const char* cells;
    int par;
};
const UbLevel UB_LEVELS[] = {
    {"GoHHoo" "GEEoCC" "GAAooK" "oJJoBK" "DDFFBo" "oIILLL", 2},
    {"IooCCo" "IJJoBF" "AAooBF" "oooooo" "EEEGoD" "oHHGoD", 3},
    {"EECCoo" "oooFoo" "AAoFDI" "HoooDI" "HGGooo" "HBBBoo", 4},
    {"ooIIoo" "oCCJJM" "AABooM" "KEBoLL" "KEDDFF" "oEGGHH", 5},
    {"ooFFoo" "KKDIIE" "AADooE" "CCoBJE" "GGGBJo" "ooLLHH", 6},
    {"ooooDD" "KGGoFF" "KAAoCI" "KBBBCI" "oJJJEI" "ooHHEo", 7},
    {"CCCJJJ" "DDDBBo" "AAooLo" "oGGoLo" "FKEEII" "FKoHHo", 8},
    {"oBBGCo" "ooJGCo" "AAJGoo" "ooJoDD" "oFFEEH" "oooIIH", 9},
    {"HoCMMM" "HoCoKF" "HAAGKF" "oEEGKo" "BLJooD" "BLJIID", 10},
    {"MEKKHo" "MEoDHF" "AALDHF" "JNLBBo" "JNoCCo" "oIIGGo", 11},
    {"ooEEFF" "oooHHo" "oAAooB" "CCCGGB" "KKDIoB" "ooDIJJ", 12},
    {"HHGBBo" "ooGDDo" "AAGooF" "oCCLLF" "EJooKF" "EJIIKo", 13},
    {"JHMMoI" "JHCCCI" "AAGNoB" "ooGNKB" "FoEEKo" "FoDDLL", 14},
    {"oooGBo" "oooGBo" "oAAGBD" "ooEFFD" "oCEoII" "oCoHHo", 15},
    {"GKKIDJ" "GooIDJ" "AAEooJ" "ooEoCo" "ooBHCo" "LLBHFF", 16},
    {"IooooC" "IoFFHC" "AABoHo" "EEBoHG" "oJDDDG" "oJKKoo", 17},
    {"oKKKEE" "BBFooo" "AAFoJC" "oooDJC" "HIIDoL" "HoGGGL", 18},
    {"oMMoBo" "HGKKBJ" "HGAABJ" "IIoCoJ" "oLDCFF" "oLDEEE", 19},
    {"FCCIoo" "FoDIGL" "AADJGL" "HHKJGo" "ooKooE" "oBBBoE", 21},
    {"oLLIIH" "oFFFBH" "JAAoBD" "JoEoBD" "JoECCo" "GGooKK", 22},
    {"KGGCBD" "KooCBD" "oAAoBo" "JoHHHo" "JIELLF" "oIEooF", 23},
    {"oMLKKo" "oMLooE" "oAADFE" "JJHDFo" "GoHDIB" "GoCCIB", 25},
};
constexpr int UB_COUNT = sizeof(UB_LEVELS) / sizeof(UB_LEVELS[0]);

struct UbBlock {
    int x, y, len;
    bool horiz;
    lv_obj_t* obj;
};

struct Unblock {
    int level = 0, moves = 0;
    bool solved = false;
    std::vector<UbBlock> blocks;  // [0] is the red block
    lv_point_t press;             // drag: where it started, and how far the block may go (px)
    int lo = 0, hi = 0, off = 0;
    lv_obj_t* board;
    LevelBar bar;
};

bool ub_free(const Unblock* u, int x, int y, const UbBlock* skip) {
    if (x < 0 || y < 0 || x >= UB || y >= UB) return false;
    for (auto& b : u->blocks) {
        if (&b == skip) continue;
        if (b.horiz ? y == b.y && x >= b.x && x < b.x + b.len : x == b.x && y >= b.y && y < b.y + b.len) return false;
    }
    return true;
}

void ub_place(UbBlock& b, int off = 0) {
    lv_obj_set_pos(b.obj, UB_PAD + b.x * UB_CELL + 2 + (b.horiz ? off : 0), UB_PAD + b.y * UB_CELL + 2 + (b.horiz ? 0 : off));
}

void ub_info(Unblock* u) {
    if (u->solved && u->level + 1 >= UB_COUNT)
        lv_label_set_text_fmt(u->bar.info, "Solved in %d!  -  That was the last one", u->moves);
    else if (u->solved)
        lv_label_set_text_fmt(u->bar.info, "Solved in %d (best %d)  -  Tap for next", u->moves, UB_LEVELS[u->level].par);
    else
        lv_label_set_text_fmt(u->bar.info, "Level %d/%d  -  Moves %d  -  Best %d", u->level + 1, UB_COUNT, u->moves,
                              UB_LEVELS[u->level].par);
    bar_update(u->bar, "unblock", u->level, UB_COUNT);
}

void ub_load(Unblock* u, int level);

void ub_drag(Unblock* u, int i, lv_event_code_t code) {
    UbBlock& b = u->blocks[i];
    lv_point_t pt;
    lv_indev_get_point(lv_indev_active(), &pt);
    if (code == LV_EVENT_PRESSED) {
        // How far it can slide each way before it touches another block
        int lo = 0, hi = 0;
        if (b.horiz) {
            while (ub_free(u, b.x + lo - 1, b.y, &b)) lo--;
            while (ub_free(u, b.x + b.len + hi, b.y, &b)) hi++;
        } else {
            while (ub_free(u, b.x, b.y + lo - 1, &b)) lo--;
            while (ub_free(u, b.x, b.y + b.len + hi, &b)) hi++;
        }
        u->press = pt;
        u->lo = lo * UB_CELL;
        u->hi = hi * UB_CELL;
        u->off = 0;
    } else if (code == LV_EVENT_PRESSING) {
        u->off = LV_CLAMP(u->lo, b.horiz ? pt.x - u->press.x : pt.y - u->press.y, u->hi);
        ub_place(b, u->off);  // follows the finger, snaps to a cell on release
    } else {
        int cells = (u->off + (u->off >= 0 ? UB_CELL / 2 : -UB_CELL / 2)) / UB_CELL;
        (b.horiz ? b.x : b.y) += cells;
        ub_place(b);
        u->off = 0;
        if (!cells) return;
        u->moves++;
        lv_display_trigger_activity(nullptr);
        if (u->blocks[0].x + u->blocks[0].len == UB) {
            u->solved = true;
            save_best("unblock", u->level + 1);
            ui::anim_translate_x(u->blocks[0].obj, 0, 2 * UB_CELL, theme::ANIM_NORMAL);  // out through the exit
        }
        ub_info(u);
    }
}

void ub_load(Unblock* u, int level) {
    auto& p = theme::p();
    u->level = level;
    u->moves = 0;
    u->solved = false;
    for (auto& b : u->blocks) lv_obj_delete(b.obj);
    u->blocks.clear();
    const char* s = UB_LEVELS[level].cells;
    for (char ch = 'A'; ch <= 'Z'; ch++) {
        int first = -1, last = -1, n = 0;
        for (int i = 0; i < UB * UB; i++)
            if (s[i] == ch) {
                if (first < 0) first = i;
                last = i;
                n++;
            }
        if (n) u->blocks.push_back({first % UB, first / UB, n, last / UB == first / UB, nullptr});
    }
    for (size_t i = 0; i < u->blocks.size(); i++) {
        UbBlock& b = u->blocks[i];
        lv_obj_t* o = ui::box(u->board);
        lv_obj_set_size(o, (b.horiz ? b.len : 1) * UB_CELL - 4, (b.horiz ? 1 : b.len) * UB_CELL - 4);
        lv_obj_set_style_radius(o, 10, 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(o, i == 0 ? lv_color_hex(0xE5484D) : b.horiz ? lv_color_hex(0xD9A066) : lv_color_hex(0xB9834F), 0);
        lv_obj_set_style_border_width(o, 2, 0);
        lv_obj_set_style_border_color(o, p.surface, 0);
        lv_obj_set_style_border_opa(o, LV_OPA_40, 0);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_GESTURE_BUBBLE);  // a drag mustn't swipe the page back
        b.obj = o;
        ub_place(b);
        for (auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED})
            ui::on_event(o, code, [u, i, code](lv_event_t*) {
                if (!u->solved) ub_drag(u, i, code);
            });
    }
    ub_info(u);
}

} // namespace

void games::clear(const char* game) { settings::set_int(best_key(game).c_str(), 0); }

void games::snake(lv_obj_t* c) {
    auto* s = new Snake();
    s->info = info_label(c);
    s->board = board_box(c, SN * SN_CELL + 2 * SN_PAD);
    s->timer = lv_timer_create(snake_step, 180, s);
    lv_obj_add_event_cb(s->board, snake_draw, LV_EVENT_DRAW_MAIN_END, s);
    ui::on_event(s->board, LV_EVENT_GESTURE, [s](lv_event_t*) {
        lv_dir_t d = swipe();
        int dx = d == LV_DIR_LEFT ? -1 : d == LV_DIR_RIGHT ? 1 : 0;
        int dy = d == LV_DIR_TOP ? -1 : d == LV_DIR_BOTTOM ? 1 : 0;
        if (!dx && !dy) return;
        if (dx == -s->dx && dy == -s->dy) return;  // no turning back into itself
        s->next_dx = dx;
        s->next_dy = dy;
        s->started = true;
    });
    ui::on_event(s->board, LV_EVENT_SHORT_CLICKED, [s](lv_event_t*) {
        if (s->over) snake_reset(s);
    });
    ui::on_event(s->board, LV_EVENT_DELETE, [s](lv_event_t*) {
        lv_timer_delete(s->timer);
        delete s;
    });
    snake_reset(s);
}

void games::g2048(lv_obj_t* c) {
    auto* g = new Game2048();
    g->info = info_label(c);
    lv_obj_t* b = board_box(c, G * G_TILE + (G + 1) * G_GAP);
    for (int y = 0; y < G; y++)
        for (int x = 0; x < G; x++) {
            lv_obj_t* t = ui::box(b);
            lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_size(t, G_TILE, G_TILE);
            lv_obj_set_pos(t, G_GAP + x * (G_TILE + G_GAP), G_GAP + y * (G_TILE + G_GAP));
            lv_obj_set_style_radius(t, 10, 0);
            lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
            g->tiles[y][x] = t;
            g->labels[y][x] = ui::label(t, "", lv_color_white(), FONT_DISPLAY);
            lv_obj_center(g->labels[y][x]);
        }
    ui::on_event(b, LV_EVENT_GESTURE, [g](lv_event_t*) {
        if (g->over) return;
        lv_dir_t d = swipe();
        if (d == LV_DIR_NONE || !g_move(g, d)) return;
        g_spawn(g);
        g->over = g_stuck(g);
        if (g->over) save_best("2048", g->score);
        g_paint(g);
    });
    ui::on_event(b, LV_EVENT_SHORT_CLICKED, [g](lv_event_t*) {
        if (g->over) g_reset(g);
    });
    ui::on_event(b, LV_EVENT_DELETE, [g](lv_event_t*) {
        save_best("2048", g->score);
        delete g;
    });
    g_reset(g);
}

void games::tictactoe(lv_obj_t* c) {
    auto& p = theme::p();
    auto* t = new Ttt();
    t->info = info_label(c);
    constexpr int CELL = 96, GAP = 8;
    lv_obj_t* b = board_box(c, 3 * CELL + 4 * GAP);
    for (int i = 0; i < 9; i++) {
        lv_obj_t* cell = ui::box(b);
        lv_obj_set_size(cell, CELL, CELL);
        lv_obj_set_pos(cell, GAP + (i % 3) * (CELL + GAP), GAP + (i / 3) * (CELL + GAP));
        lv_obj_set_style_radius(cell, 14, 0);
        lv_obj_set_style_bg_color(cell, p.surface3, 0);
        lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(ui::label(cell, "", p.accent, FONT_LOGO));
        t->buttons[i] = cell;
        ui::on_click(cell, [t, i] {
            if (t->done) return ttt_reset(t);
            if (t->cell[i] != ' ') return;
            t->cell[i] = 'X';
            char w = winner(t->cell);
            if (!w) {
                int m = ai_move(t->cell);
                if (m >= 0) t->cell[m] = 'O';
                w = winner(t->cell);
            }
            ttt_paint(t);
            if (w) ttt_end(t, w);
        });
    }
    ui::on_event(b, LV_EVENT_DELETE, [t](lv_event_t*) { delete t; });
    ttt_reset(t);
}

void games::breakout(lv_obj_t* c) {
    auto* g = new Breakout();
    g->bar = level_bar(
        c,
        [g](int step) {
            int to = g->level + step;
            if (to >= 0 && to < unlocked("breakout", BK_COUNT)) bk_load(g, to);
        },
        [g] { bk_load(g, g->level); });
    g->board = board_box(c, BK);
    g->timer = lv_timer_create(bk_step, BK_TICK, g);
    lv_obj_add_event_cb(g->board, bk_draw, LV_EVENT_DRAW_MAIN_END, g);
    ui::on_event(g->board, LV_EVENT_PRESSING, [g](lv_event_t*) {
        if (g->over || g->cleared) return;
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        lv_area_t a;
        lv_obj_get_coords(g->board, &a);
        bk_invalidate(g, 0, BK_PY - 1, BK - 1, BK_PY + BK_PH + 1);
        g->px = LV_CLAMP(BK_PW / 2, pt.x - a.x1, BK - BK_PW / 2);
        bk_invalidate(g, 0, BK_PY - 1, BK - 1, BK_PY + BK_PH + 1);
        if (!g->launched) {  // the ball rides on the paddle until launched
            bk_invalidate_ball(g);
            bk_serve(g);
            bk_invalidate_ball(g);
        }
    });
    ui::on_event(g->board, LV_EVENT_RELEASED, [g](lv_event_t*) {
        if (g->over) return bk_load(g, g->level);
        if (g->cleared) {
            if (g->level + 1 < BK_COUNT) bk_load(g, g->level + 1);
            return;
        }
        if (g->launched) return;
        float rel = ((int)(hal::random32() % 61) - 30) / 100.0f;  // a little to either side
        g->vx = bk_speed(g) * sinf(rel);
        g->vy = -bk_speed(g) * cosf(rel);
        g->launched = true;
        bk_info(g);
    });
    ui::on_event(g->board, LV_EVENT_DELETE, [g](lv_event_t*) {
        lv_timer_delete(g->timer);
        delete g;
    });
    bk_load(g, unlocked("breakout", BK_COUNT) - 1);
}

void games::unblock(lv_obj_t* c) {
    auto& p = theme::p();
    auto* u = new Unblock();
    u->bar = level_bar(
        c,
        [u](int step) {
            int to = u->level + step;
            if (to >= 0 && to < unlocked("unblock", UB_COUNT)) ub_load(u, to);
        },
        [u] { ub_load(u, u->level); });
    u->board = board_box(c, UB * UB_CELL + 2 * UB_PAD);
    lv_obj_t* exit = ui::box(u->board);  // the gap the red block leaves through
    lv_obj_set_size(exit, 4, UB_CELL - 16);
    lv_obj_set_pos(exit, UB * UB_CELL + 2 * UB_PAD - 4, UB_PAD + 2 * UB_CELL + 8);
    lv_obj_set_style_bg_color(exit, lv_color_hex(0xE5484D), 0);
    lv_obj_set_style_bg_opa(exit, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(u->board, 0, 0);
    lv_obj_set_style_bg_color(u->board, p.surface3, 0);
    ui::on_event(u->board, LV_EVENT_SHORT_CLICKED, [u](lv_event_t*) {
        if (u->solved && u->level + 1 < UB_COUNT) ub_load(u, u->level + 1);
    });
    ui::on_event(u->board, LV_EVENT_DELETE, [u](lv_event_t*) {
        u->blocks.clear();  // the blocks are the board's children: LVGL deletes them
        delete u;
    });
    ub_load(u, unlocked("unblock", UB_COUNT) - 1);
}
