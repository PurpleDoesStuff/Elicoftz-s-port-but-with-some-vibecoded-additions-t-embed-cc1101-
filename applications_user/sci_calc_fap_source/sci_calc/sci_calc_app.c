/**
 * Sci Calc — a scientific calculator for the Flipper GUI (ported board/
 * firmware agnostic: only uses the standard canvas/input API, so it should
 * work on the T-Embed CC1101 port the same as on real Flipper hardware).
 *
 * Supports: + - * / ^ ( ) . , the variable x, constants pi/e, and the
 * functions sin cos tan sqrt ln log abs exp. Also supports a numeric
 * definite integral (Simpson's rule) and plotting y = f(x) over a chosen
 * x-range.
 *
 * UI: there is no physical keyboard, so entry works like an old T9 picker —
 * Up/Down steps through one token at a time, Left/Right jumps 8 tokens at a
 * time, Ok inserts the highlighted token (or runs its action), Back always
 * steps back one level (sub-mode -> keypad -> exit app).
 *
 * Known convention: unary minus binds tighter than ^ here, so "-2^2"
 * evaluates as (-2)^2 = 4, not -(2^2) = -4. Use parentheses if you want the
 * other reading.
 */
#include <furi.h>
#include <input/input.h>
#include <gui/gui.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#define CALC_PI 3.14159265358979323846
#define CALC_E 2.71828182845904523536

#define EXPR_MAX  48
#define BOUND_MAX 24
#define MSG_MAX   64

/* ---------------------------------------------------------------------- */
/* Token picker                                                           */
/* ---------------------------------------------------------------------- */

typedef enum {
    TokActInsert,
    TokActDel,
    TokActClr,
    TokActEval, /* "=" : evaluate expr (keypad mode) or confirm a bound (sub-modes) */
    TokActIntegral,
    TokActGraph,
} TokenAction;

typedef struct {
    const char* label;
    const char* text; /* only used when action == TokActInsert */
    TokenAction action;
} CalcToken;

static const CalcToken TOKENS[] = {
    {"7", "7", TokActInsert},
    {"8", "8", TokActInsert},
    {"9", "9", TokActInsert},
    {"4", "4", TokActInsert},
    {"5", "5", TokActInsert},
    {"6", "6", TokActInsert},
    {"1", "1", TokActInsert},
    {"2", "2", TokActInsert},
    {"3", "3", TokActInsert},
    {"0", "0", TokActInsert},
    {".", ".", TokActInsert},
    {"+", "+", TokActInsert},
    {"-", "-", TokActInsert},
    {"*", "*", TokActInsert},
    {"/", "/", TokActInsert},
    {"^", "^", TokActInsert},
    {"(", "(", TokActInsert},
    {")", ")", TokActInsert},
    {"x", "x", TokActInsert},
    {"pi", "pi", TokActInsert},
    {"e", "e", TokActInsert},
    {"sin(", "sin(", TokActInsert},
    {"cos(", "cos(", TokActInsert},
    {"tan(", "tan(", TokActInsert},
    {"sqrt(", "sqrt(", TokActInsert},
    {"ln(", "ln(", TokActInsert},
    {"log(", "log(", TokActInsert},
    {"abs(", "abs(", TokActInsert},
    {"exp(", "exp(", TokActInsert},
    {"DEL", NULL, TokActDel},
    {"CLR", NULL, TokActClr},
    {"=", NULL, TokActEval},
    {"INTEGRAL", NULL, TokActIntegral},
    {"GRAPH", NULL, TokActGraph},
};
#define TOKEN_COUNT (sizeof(TOKENS) / sizeof(TOKENS[0]))

/* ---------------------------------------------------------------------- */
/* App state                                                               */
/* ---------------------------------------------------------------------- */

typedef enum {
    CalcModeKeypad,
    CalcModeIntegralA,
    CalcModeIntegralB,
    CalcModeGraphMin,
    CalcModeGraphMax,
    CalcModeResult,
    CalcModeGraph,
} CalcMode;

typedef struct {
    char expr[EXPR_MAX + 1];
    size_t expr_len;
    char bound_buf[BOUND_MAX + 1];
    size_t bound_len;
    size_t sel;
    CalcMode mode;
    bool error;
    char message[MSG_MAX];
    double int_a;
    double int_b;
    double graph_min;
    double graph_max;
    FuriMutex* mutex;
} CalcState;

/* ---------------------------------------------------------------------- */
/* Expression parser / evaluator (recursive descent)                      */
/* ---------------------------------------------------------------------- */

typedef struct {
    const char* s;
    size_t pos;
    size_t len;
    bool error;
    double x_value;
} Parser;

static double parse_expr(Parser* p);

static void parser_skip_ws(Parser* p) {
    while(p->pos < p->len && p->s[p->pos] == ' ') p->pos++;
}

static char parser_peek(Parser* p) {
    parser_skip_ws(p);
    return p->pos < p->len ? p->s[p->pos] : '\0';
}

static bool parser_match_word(Parser* p, const char* word) {
    parser_skip_ws(p);
    size_t wl = strlen(word);
    if(p->pos + wl <= p->len && strncmp(p->s + p->pos, word, wl) == 0) {
        p->pos += wl;
        return true;
    }
    return false;
}

static double parse_primary(Parser* p) {
    parser_skip_ws(p);
    if(p->error) return 0.0;
    char c = parser_peek(p);

    if(c == '(') {
        p->pos++;
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        return v;
    }

    if(parser_match_word(p, "sin(")) {
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        return sin(v);
    }
    if(parser_match_word(p, "cos(")) {
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        return cos(v);
    }
    if(parser_match_word(p, "tan(")) {
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        return tan(v);
    }
    if(parser_match_word(p, "sqrt(")) {
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        if(v < 0.0) {
            p->error = true;
            return 0.0;
        }
        return sqrt(v);
    }
    if(parser_match_word(p, "ln(")) {
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        if(v <= 0.0) {
            p->error = true;
            return 0.0;
        }
        return log(v);
    }
    if(parser_match_word(p, "log(")) {
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        if(v <= 0.0) {
            p->error = true;
            return 0.0;
        }
        return log10(v);
    }
    if(parser_match_word(p, "abs(")) {
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        return fabs(v);
    }
    if(parser_match_word(p, "exp(")) {
        double v = parse_expr(p);
        if(parser_peek(p) == ')')
            p->pos++;
        else
            p->error = true;
        return exp(v);
    }
    if(parser_match_word(p, "pi")) {
        return CALC_PI;
    }

    if(c == 'x') {
        p->pos++;
        return p->x_value;
    }
    if(c == 'e') {
        p->pos++;
        return CALC_E;
    }

    if((c >= '0' && c <= '9') || c == '.') {
        size_t start = p->pos;
        while(p->pos < p->len &&
              ((p->s[p->pos] >= '0' && p->s[p->pos] <= '9') || p->s[p->pos] == '.'))
            p->pos++;
        if(p->pos == start) {
            p->error = true;
            return 0.0;
        }
        char buf[32];
        size_t n = p->pos - start;
        if(n >= sizeof(buf)) n = sizeof(buf) - 1;
        memcpy(buf, p->s + start, n);
        buf[n] = '\0';
        return atof(buf);
    }

    p->error = true;
    return 0.0;
}

static double parse_unary(Parser* p) {
    parser_skip_ws(p);
    char c = parser_peek(p);
    if(c == '-') {
        p->pos++;
        return -parse_unary(p);
    }
    if(c == '+') {
        p->pos++;
        return parse_unary(p);
    }
    return parse_primary(p);
}

static double parse_power(Parser* p) {
    double base = parse_unary(p);
    parser_skip_ws(p);
    if(parser_peek(p) == '^') {
        p->pos++;
        double exponent = parse_power(p); /* right-associative */
        return pow(base, exponent);
    }
    return base;
}

static double parse_term(Parser* p) {
    double v = parse_power(p);
    for(;;) {
        parser_skip_ws(p);
        char c = parser_peek(p);
        if(c == '*') {
            p->pos++;
            v *= parse_power(p);
        } else if(c == '/') {
            p->pos++;
            double d = parse_power(p);
            if(d == 0.0) {
                p->error = true;
                return 0.0;
            }
            v /= d;
        } else {
            break;
        }
    }
    return v;
}

static double parse_expr(Parser* p) {
    double v = parse_term(p);
    for(;;) {
        parser_skip_ws(p);
        char c = parser_peek(p);
        if(c == '+') {
            p->pos++;
            v += parse_term(p);
        } else if(c == '-') {
            p->pos++;
            v -= parse_term(p);
        } else {
            break;
        }
    }
    return v;
}

/* Evaluates `expr` with the variable x bound to x_value. Returns false on
 * any parse error, trailing garbage, or a non-finite result. */
static bool evaluate_expr(const char* expr, double x_value, double* out) {
    size_t len = strlen(expr);
    if(len == 0) return false;
    Parser p = {.s = expr, .pos = 0, .len = len, .error = false, .x_value = x_value};
    double v = parse_expr(&p);
    parser_skip_ws(&p);
    if(p.error || p.pos != p.len || !isfinite(v)) return false;
    *out = v;
    return true;
}

/* Definite integral of expr(x) from a to b via composite Simpson's rule. */
static bool integral_simpson(const char* expr, double a, double b, double* out) {
    const int n = 200; /* must be even */
    double h = (b - a) / n;
    double val;
    if(!evaluate_expr(expr, a, &val)) return false;
    double sum = val;
    if(!evaluate_expr(expr, b, &val)) return false;
    sum += val;
    for(int i = 1; i < n; i++) {
        double xi = a + i * h;
        if(!evaluate_expr(expr, xi, &val)) return false;
        sum += (i % 2 == 0 ? 2.0 : 4.0) * val;
    }
    double result = sum * h / 3.0;
    if(!isfinite(result)) return false;
    *out = result;
    return true;
}

/* ---------------------------------------------------------------------- */
/* Buffer helpers (expr vs. the scratch buffer used for bound entry)      */
/* ---------------------------------------------------------------------- */

static char* active_buf(CalcState* s, size_t* len) {
    if(s->mode == CalcModeKeypad) {
        *len = s->expr_len;
        return s->expr;
    }
    *len = s->bound_len;
    return s->bound_buf;
}

static size_t active_buf_cap(CalcState* s) {
    return (s->mode == CalcModeKeypad) ? EXPR_MAX : BOUND_MAX;
}

static void active_len_set(CalcState* s, size_t n) {
    if(s->mode == CalcModeKeypad)
        s->expr_len = n;
    else
        s->bound_len = n;
}

/* ---------------------------------------------------------------------- */
/* Token actions                                                          */
/* ---------------------------------------------------------------------- */

static void apply_token(CalcState* s, const CalcToken* tok) {
    switch(tok->action) {
    case TokActInsert: {
        size_t len;
        char* buf = active_buf(s, &len);
        size_t cap = active_buf_cap(s);
        size_t tl = strlen(tok->text);
        if(len + tl <= cap) {
            memcpy(buf + len, tok->text, tl);
            len += tl;
            buf[len] = '\0';
            active_len_set(s, len);
        }
        break;
    }
    case TokActDel: {
        size_t len;
        char* buf = active_buf(s, &len);
        if(len > 0) {
            len--;
            buf[len] = '\0';
            active_len_set(s, len);
        }
        break;
    }
    case TokActClr: {
        size_t len;
        char* buf = active_buf(s, &len);
        buf[0] = '\0';
        active_len_set(s, 0);
        break;
    }
    case TokActEval: {
        if(s->mode == CalcModeKeypad) {
            if(strchr(s->expr, 'x')) {
                snprintf(s->message, sizeof(s->message), "Error: x needs Graph/Integral");
                s->error = true;
            } else {
                double v;
                if(evaluate_expr(s->expr, 0.0, &v)) {
                    snprintf(s->message, sizeof(s->message), "= %.6g", v);
                    s->error = false;
                } else {
                    snprintf(s->message, sizeof(s->message), "Error: bad expression");
                    s->error = true;
                }
            }
            s->mode = CalcModeResult;
        } else if(s->mode == CalcModeIntegralA) {
            double v;
            if(s->bound_len > 0 && evaluate_expr(s->bound_buf, 0.0, &v)) {
                s->int_a = v;
                s->bound_buf[0] = '\0';
                s->bound_len = 0;
                s->mode = CalcModeIntegralB;
            } else {
                snprintf(s->message, sizeof(s->message), "Error: bad lower bound");
                s->error = true;
                s->mode = CalcModeResult;
            }
        } else if(s->mode == CalcModeIntegralB) {
            double v;
            if(s->bound_len > 0 && evaluate_expr(s->bound_buf, 0.0, &v)) {
                s->int_b = v;
                double result;
                if(s->expr_len == 0) {
                    snprintf(s->message, sizeof(s->message), "Error: empty expression");
                    s->error = true;
                } else if(integral_simpson(s->expr, s->int_a, s->int_b, &result)) {
                    snprintf(s->message, sizeof(s->message), "Integral = %.6g", result);
                    s->error = false;
                } else {
                    snprintf(s->message, sizeof(s->message), "Error: integral failed");
                    s->error = true;
                }
            } else {
                snprintf(s->message, sizeof(s->message), "Error: bad upper bound");
                s->error = true;
            }
            s->mode = CalcModeResult;
        } else if(s->mode == CalcModeGraphMin) {
            double v;
            if(s->bound_len > 0 && evaluate_expr(s->bound_buf, 0.0, &v)) {
                s->graph_min = v;
                s->bound_buf[0] = '\0';
                s->bound_len = 0;
                s->mode = CalcModeGraphMax;
            } else {
                snprintf(s->message, sizeof(s->message), "Error: bad x-min");
                s->error = true;
                s->mode = CalcModeResult;
            }
        } else if(s->mode == CalcModeGraphMax) {
            double v;
            if(s->bound_len > 0 && evaluate_expr(s->bound_buf, 0.0, &v) && v > s->graph_min) {
                s->graph_max = v;
                if(s->expr_len == 0) {
                    snprintf(s->message, sizeof(s->message), "Error: empty expression");
                    s->error = true;
                    s->mode = CalcModeResult;
                } else {
                    s->mode = CalcModeGraph;
                }
            } else {
                snprintf(s->message, sizeof(s->message), "Error: x-max must be > x-min");
                s->error = true;
                s->mode = CalcModeResult;
            }
        }
        break;
    }
    case TokActIntegral:
        if(s->mode == CalcModeKeypad) {
            if(s->expr_len == 0) {
                snprintf(s->message, sizeof(s->message), "Error: enter expression first");
                s->error = true;
                s->mode = CalcModeResult;
            } else {
                s->bound_buf[0] = '\0';
                s->bound_len = 0;
                s->mode = CalcModeIntegralA;
            }
        }
        break;
    case TokActGraph:
        if(s->mode == CalcModeKeypad) {
            if(s->expr_len == 0) {
                snprintf(s->message, sizeof(s->message), "Error: enter expression first");
                s->error = true;
                s->mode = CalcModeResult;
            } else {
                s->bound_buf[0] = '\0';
                s->bound_len = 0;
                s->mode = CalcModeGraphMin;
            }
        }
        break;
    }
}

/* ---------------------------------------------------------------------- */
/* Drawing                                                                 */
/* ---------------------------------------------------------------------- */

static void draw_truncated(Canvas* canvas, int32_t x, int32_t y, const char* s) {
    size_t len = strlen(s);
    const size_t max_chars = 20;
    if(len <= max_chars) {
        canvas_draw_str(canvas, x, y, s);
    } else {
        char buf[24];
        snprintf(buf, sizeof(buf), "...%s", s + (len - (max_chars - 3)));
        canvas_draw_str(canvas, x, y, buf);
    }
}

#define GRAPH_W 128
#define GRAPH_H 64

static void render_graph(Canvas* canvas, CalcState* s) {
    double samples[GRAPH_W];
    bool valid[GRAPH_W];
    double ymin = 1e300, ymax = -1e300;
    bool any = false;

    for(int px = 0; px < GRAPH_W; px++) {
        double xx = s->graph_min + (s->graph_max - s->graph_min) * px / (double)(GRAPH_W - 1);
        double val;
        if(evaluate_expr(s->expr, xx, &val) && isfinite(val)) {
            samples[px] = val;
            valid[px] = true;
            if(val < ymin) ymin = val;
            if(val > ymax) ymax = val;
            any = true;
        } else {
            valid[px] = false;
        }
    }

    if(!any || ymax <= ymin) {
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 4, 32, "No valid points to plot");
        canvas_draw_str(canvas, 4, 62, "BACK: edit");
        return;
    }

    int plot_h = GRAPH_H - 9; /* reserve bottom row for the range label */

    if(ymin <= 0.0 && ymax >= 0.0) {
        int yaxis = plot_h - 1 - (int)((0.0 - ymin) / (ymax - ymin) * (plot_h - 1));
        for(int px = 0; px < GRAPH_W; px += 4) canvas_draw_dot(canvas, px, yaxis);
    }

    for(int px = 0; px < GRAPH_W - 1; px++) {
        if(!valid[px] || !valid[px + 1]) continue;
        int y0 = plot_h - 1 - (int)((samples[px] - ymin) / (ymax - ymin) * (plot_h - 1));
        int y1 = plot_h - 1 - (int)((samples[px + 1] - ymin) / (ymax - ymin) * (plot_h - 1));
        canvas_draw_line(canvas, px, y0, px + 1, y1);
    }

    canvas_set_font(canvas, FontSecondary);
    char label[48];
    snprintf(
        label, sizeof(label), "x:[%.2g,%.2g] y:[%.2g,%.2g]", s->graph_min, s->graph_max, ymin,
        ymax);
    canvas_draw_str(canvas, 1, GRAPH_H - 1, label);
}

static void draw_callback(Canvas* canvas, void* ctx) {
    CalcState* state = ctx;
    furi_mutex_acquire(state->mutex, FuriWaitForever);
    canvas_clear(canvas);

    if(state->mode == CalcModeGraph) {
        render_graph(canvas, state);
        furi_mutex_release(state->mutex);
        return;
    }

    if(state->mode == CalcModeResult) {
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 8, "Expr:");
        draw_truncated(canvas, 2, 18, state->expr_len ? state->expr : "(empty)");
        canvas_draw_frame(canvas, 2, 26, 124, 26);
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str(canvas, 6, 42, state->message);
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 62, "BACK: continue editing");
        furi_mutex_release(state->mutex);
        return;
    }

    const char* title;
    const char* buf;
    switch(state->mode) {
    case CalcModeIntegralA:
        title = "Integral: enter a";
        buf = state->bound_buf;
        break;
    case CalcModeIntegralB:
        title = "Integral: enter b";
        buf = state->bound_buf;
        break;
    case CalcModeGraphMin:
        title = "Graph: enter x-min";
        buf = state->bound_buf;
        break;
    case CalcModeGraphMax:
        title = "Graph: enter x-max";
        buf = state->bound_buf;
        break;
    default:
        title = "f(x) =";
        buf = state->expr;
        break;
    }

    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 8, title);
    draw_truncated(canvas, 2, 18, buf[0] ? buf : "(empty)");
    canvas_draw_line(canvas, 0, 20, 127, 20);

    const CalcToken* cur = &TOKENS[state->sel];
    const CalcToken* prev = &TOKENS[(state->sel == 0) ? TOKEN_COUNT - 1 : state->sel - 1];
    const CalcToken* next = &TOKENS[(state->sel + 1) % TOKEN_COUNT];

    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 6, 29, prev->label);

    canvas_draw_frame(canvas, 2, 32, 70, 14);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 6, 42, cur->label);

    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 6, 55, next->label);

    char idx[16];
    snprintf(idx, sizeof(idx), "%u/%u", (unsigned)(state->sel + 1), (unsigned)TOKEN_COUNT);
    canvas_draw_str(canvas, 80, 42, idx);

    canvas_draw_str(canvas, 2, 63, "OK:add  </>:jump8");

    furi_mutex_release(state->mutex);
}

/* ---------------------------------------------------------------------- */
/* Input + entry point                                                     */
/* ---------------------------------------------------------------------- */

static void input_callback(InputEvent* event, void* ctx) {
    FuriMessageQueue* queue = ctx;
    furi_message_queue_put(queue, event, FuriWaitForever);
}

int32_t sci_calc_app(void* p) {
    UNUSED(p);

    CalcState* state = malloc(sizeof(CalcState));
    memset(state, 0, sizeof(CalcState));
    state->mode = CalcModeKeypad;
    state->sel = 0;
    state->mutex = furi_mutex_alloc(FuriMutexTypeNormal);

    FuriMessageQueue* event_queue = furi_message_queue_alloc(8, sizeof(InputEvent));

    ViewPort* view_port = view_port_alloc();
    view_port_draw_callback_set(view_port, draw_callback, state);
    view_port_input_callback_set(view_port, input_callback, event_queue);

    Gui* gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(gui, view_port, GuiLayerFullscreen);

    InputEvent event;
    bool running = true;
    while(running) {
        if(furi_message_queue_get(event_queue, &event, 100) == FuriStatusOk) {
            furi_mutex_acquire(state->mutex, FuriWaitForever);
            bool nav = (event.type == InputTypeShort || event.type == InputTypeRepeat);

            if(event.key == InputKeyBack && event.type == InputTypeShort) {
                if(state->mode == CalcModeResult) {
                    state->mode = CalcModeKeypad;
                    state->error = false;
                } else if(
                    state->mode == CalcModeGraph || state->mode == CalcModeIntegralA ||
                    state->mode == CalcModeIntegralB || state->mode == CalcModeGraphMin ||
                    state->mode == CalcModeGraphMax) {
                    state->mode = CalcModeKeypad;
                } else {
                    running = false;
                }
            } else if(event.key == InputKeyUp && nav) {
                state->sel = (state->sel == 0) ? TOKEN_COUNT - 1 : state->sel - 1;
            } else if(event.key == InputKeyDown && nav) {
                state->sel = (state->sel + 1) % TOKEN_COUNT;
            } else if(event.key == InputKeyLeft && nav) {
                state->sel = (state->sel >= 8) ? state->sel - 8 : TOKEN_COUNT - 1;
            } else if(event.key == InputKeyRight && nav) {
                state->sel = (state->sel + 8) % TOKEN_COUNT;
            } else if(event.key == InputKeyOk && event.type == InputTypeShort) {
                apply_token(state, &TOKENS[state->sel]);
            }

            furi_mutex_release(state->mutex);
            view_port_update(view_port);
        }
    }

    gui_remove_view_port(gui, view_port);
    furi_record_close(RECORD_GUI);
    view_port_free(view_port);
    furi_message_queue_free(event_queue);
    furi_mutex_free(state->mutex);
    free(state);
    return 0;
}
