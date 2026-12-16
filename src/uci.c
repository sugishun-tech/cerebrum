/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2020 The Stockfish developers

  Stockfish is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Stockfish is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
#include <inttypes.h>
#include <strings.h>
#include "params.h"
#ifdef NNUE
#include "nnue.h"
#include "sfnet.h"
#endif
#include <string.h>
#include <ctype.h>

#include "evaluate.h"
#include "misc.h"
#include "movegen.h"
#include "position.h"
#include "search.h"
#include "settings.h"
#include "thread.h"
#include "timeman.h"
#include "uci.h"

extern void benchmark(Position *pos, char *str);

// FEN string of the initial position, normal chess
static const char StartFEN[] =
  "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

static char *next_token(char **s)
{
  *s += strspn(*s, " \t\r\n");
  char *word = *s;
  if (!*word) return NULL;
  *s += strcspn(*s, " \t\r\n");
  if (**s) *(*s)++ = '\0';
  return word;
}

static bool number(const char *s, uint64_t maximum, uint64_t *n)
{
  if (!s || !isdigit((unsigned char)*s)) return false;
  char *end;
  errno = 0;
  unsigned long long v = strtoull(s, &end, 10);
  if (*end || errno || v > maximum) return false;
  *n = v;
  return true;
}

// pos_set() assumes a syntactically and structurally valid position. Validate
// first, especially kings, rook files and EP before using bit scans.
static bool parse_fen(char *fen, char **input)
{
  char *fields[6] = {NULL, NULL, NULL, NULL, "0", "1"};
  for (int i = 0; i < 6; i++) {
    char *save = *input;
    char *part = next_token(input);
    if (!part || !strcmp(part, "moves")) {
      if (i < 4) return false;
      if (part) {
        // next_token inserted a NUL just after "moves". Leave the tail
        // to the caller, with the separator restored.
        if (*input > part + 5) part[5] = ' ';
        *input = save;
      }
      break;
    }
    fields[i] = part;
  }
  char board[64] = {0};
  int kings[2] = {-1,-1}, num[2] = {0}, pawns[2] = {0};
  int f = 0, r = 7;
  for (const char *p = fields[0]; *p; p++) {
    unsigned char c = *p;
    if (c == '/') {
      if (f != 8 || !r) return false;
      f = 0;
      r--;
    } else if (c >= '1' && c <= '8') {
      f += c - '0';
      if (f > 8) return false;
    } else {
      if (f >= 8 || !strchr("PNBRQKpnbrqk", c)) return false;
      int side = !!islower(c);
      if (++num[side] > 16) return false;
      if (toupper(c) == 'P' && (!r || r == 7 || ++pawns[side] > 8)) return false;
      if (toupper(c) == 'K') {
        if (kings[side] != -1) return false;
        kings[side] = r*8+f;
      }
      board[r*8+f++] = (char)c;
    }
  }
  if (f != 8 || r || kings[0] < 0 || kings[1] < 0) return false;
  bool black = !strcmp(fields[1], "b");
  if (!black && strcmp(fields[1], "w")) return false;

  if (strcmp(fields[2], "-")) {
    bool seen[2][2] = {{false}};
    for (char *p = fields[2]; *p; ++p) {
      int color = !!islower((unsigned char)*p), rank = 7 * color;
      int k = kings[color] % 8, c = toupper((unsigned char)*p);
      char rook = color ? 'r' : 'R';
      if (kings[color] / 8 != rank) return false;
      int file = c - 'A';
      if (c == 'K')
        for (file = 7; file > k && board[8*rank+file] != rook; file--) {}
      if (c == 'Q')
        for (file = 0; file < k && board[8*rank+file] != rook; file++) {}
      if (file < 0 || file >= 8 || board[8*rank+file] != rook || seen[color][file > k])
        return false;
      seen[color][file > k] = true;
    }
  }
  char *ep = fields[3];
  if (strcmp(ep, "-")) {
    if (strlen(ep) != 2 || ep[0] < 'a' || ep[0] > 'h' || ep[1] != (black ? '3' : '6'))
      return false;
    int sq = (ep[1]-'1')*8 + ep[0]-'a', push = black ? 8 : -8;
    if (board[sq] || board[sq+push] != (black ? 'P' : 'p') || board[sq-push])
      return false;
  }
  uint64_t half, full;
  if (!number(fields[4], 255, &half) || !number(fields[5], 32767, &full))
    return false;
  int n = snprintf(fen, 128, "%s %s %s %s %s %s", fields[0], fields[1], fields[2],
                   fields[3], fields[4], fields[5]);
  return n > 0 && n < 128;
}

bool position(Position *pos, char *str)
{
  char fen[128];
  char *kind = next_token(&str);
  if (!kind) return false;
  if (!strcmp(kind, "fen")) {
    if (!parse_fen(fen, &str)) return false;
    Position trial = {0};
    Stack state = {0};
    trial.st = &state;
    pos_set(&trial, fen, option_value(OPT_CHESS960));
    {
      Position *pos = &trial;
      if ((attackers_to(square_of(!stm(), KING)) & pieces_c(stm())) ||
          popcount(checkers()) > 2) return false;
    }
  } else if (!strcmp(kind, "startpos")) {
    strcpy(fen, StartFEN);
  } else return false;
  char *moves = next_token(&str);
  if (moves && strcmp(moves, "moves")) return false;

  pos->st = pos->stack + 100; // Start of circular buffer of 100 slots.
  pos_set(pos, fen, option_value(OPT_CHESS960));

  // Parse move list (if any).
  if (moves) {
    int ply = 0;

    while ((moves = next_token(&str))) {
      Move m = uci_to_move(pos, moves);
      if (!m || pos->gamePly == UINT16_MAX) {
        printf("info string Invalid move %.16s\n", moves);
        break;
      }
      do_move(pos, m, gives_check(pos, pos->st, m));
      pos->gamePly++;
      // Roll over if we reach 100 plies.
      if (++ply == 100) {
        memcpy(pos->st - 100, pos->st, StateSize);
        pos->st -= 100;
        pos_set_check_info(pos);
        ply -= 100;
      }
    }

    // Make sure that is_draw() never tries to look back more than 99 ply.
    // This is enough, since 100 ply history means draw by 50-move rule.
    if (pos->st->pliesFromNull > 99)
      pos->st->pliesFromNull = 99;

    // Now move some of the game history at the end of the circular buffer
    // in front of that buffer.
    int k = (pos->st - (pos->stack + 100)) - max(7, pos->st->pliesFromNull);
    for (; k < 0; k++)
      memcpy(pos->stack + 100 + k, pos->stack + 200 + k, StateSize);
  }

  pos->rootKeyFlip = pos->st->key;
  (pos->st-1)->endMoves = pos->moveList;

  // Clear history position keys that have not yet repeated. This ensures
  // that is_draw() does not flag as a draw the first repetition of a
  // position coming before the root position. In addition, we set
  // pos->hasRepeated to indicate whether a position has repeated since
  // the last irreversible move.
  for (int k = 0; k <= pos->st->pliesFromNull; k++) {
    int l;
    for (l = k + 4; l <= pos->st->pliesFromNull; l += 2)
      if ((pos->st - k)->key == (pos->st - l)->key)
        break;
    if (l <= pos->st->pliesFromNull)
      pos->hasRepeated = true;
    else
      (pos->st - k)->key = 0;
  }
  pos->rootKeyFlip ^= pos->st->key;
  pos->st->key ^= pos->rootKeyFlip;
  return true;
}


// setoption() is called when the engine receives the "setoption" UCI
// command. The function updates the UCI option ("name") to the given
// value ("value").

void setoption(char *str)
{
  char *kind = next_token(&str);
  if (!kind || strcmp(kind, "name")) return;
  char name[256] = "";
  size_t len = 0;
  char *part;
  while ((part = next_token(&str)) && strcmp(part, "value")) {
    size_t n = strlen(part);
    if (len + n + 1 >= sizeof(name)) return;
    if (len) name[len++] = ' ';
    memcpy(name + len, part, n + 1);
    len += n;
  }
  str += strspn(str, " \t");
  char *value = *str ? str : "<empty>";
  if (option_set_by_name(name, value)) return;
  if (extended_mode && !strncasecmp(name, "Cerebrum.", 9) && params_set(name, value)) {
    search_init();
    delayedSettings.clear = true;
    return;
  }
  printf("info string Unknown option or invalid value: %s\n", name);
}

uint64_t uci_perft(Position *pos, int depth)
{
  if (depth < 0 || depth > MAX_PLY) {
    puts("info string Invalid perft depth");
    return 0;
  }
  uint64_t n = depth == 0 ? 1 : perft(pos, depth);
  printf("\nNodes searched: %" PRIu64 "\n\n", n);
  fflush(stdout);
  return n;
}

void uci_eval(Position *pos)
{
  uci_process_settings();
  if (checkers()) {
    puts("Final evaluation: none (in check)");
    return;
  }
  pos->pawnTable = threads_main()->pawnTable;
  pos->materialTable = threads_main()->materialTable;
  pos->contempt = 0;
#ifdef NNUE
  pos->st->accumulator.state[WHITE] = ACC_INIT;
  pos->st->accumulator.state[BLACK] = ACC_INIT;
  bool sf = sfnet_loaded() && useNNUE != EVAL_CLASSICAL;
  if (sf)
    printf("NNUE evaluation          %+d (side to move, internal units)\n", sfnet_raw(pos));
#endif
  double value =
#ifdef NNUE
    sf && PARAM(EvalScale) == 100 && !PARAM(EvalTempo) ? sfnet_cp(pos) / 100.0 :
#endif
    evaluate(pos) / (double)PawnValueEg;
  printf("Final evaluation         %+.2f (white side)\n", stm() == WHITE ? value : -value);
}

static void go(Position *pos, char *str)
{
  bool ponderMode = false, restricted = false;
  Limits = (struct LimitsType){ 0 };
  char *token;
  while ((token = next_token(&str))) {
    if (!strcmp(token, "infinite")) Limits.infinite = true;
    else if (!strcmp(token, "ponder")) ponderMode = true;
    else if (!strcmp(token, "searchmoves")) restricted = true;
    else if (restricted && strlen(token) >= 4 && token[0] >= 'a' && token[0] <= 'h'
             && token[1] >= '1' && token[1] <= '8') {
      Move move = uci_to_move(pos, token);
      if (move && Limits.numSearchmoves < MAX_MOVES)
        Limits.searchmoves[Limits.numSearchmoves++] = move;
    } else {
      char *arg = next_token(&str);
      uint64_t n;
      if (!number(arg, UINT64_MAX, &n)) {
        if (arg && arg[0] == '-' && (!strcmp(token, "wtime") || !strcmp(token, "btime")))
          n = 1;
        else goto invalid;
      }
      if (!strcmp(token, "nodes")) { Limits.nodes = n ? n : 1; continue; }
      if (n > INT_MAX) goto invalid;
      int v = (int)n;
      int max_clock = INT_MAX / max(1, option_value(OPT_NODES_TIME)) / 2;
      if (!strcmp(token, "wtime")) Limits.time[WHITE] = clamp(v, 1, max_clock);
      else if (!strcmp(token, "btime")) Limits.time[BLACK] = clamp(v, 1, max_clock);
      else if (!strcmp(token, "winc")) Limits.inc[WHITE] = min(v, max_clock / 50);
      else if (!strcmp(token, "binc")) Limits.inc[BLACK] = min(v, max_clock / 50);
      else if (!strcmp(token, "movestogo")) Limits.movestogo = v;
      else if (!strcmp(token, "depth")) Limits.depth = clamp(v, 1, MAX_PLY);
      else if (!strcmp(token, "movetime")) Limits.movetime = max(1, v);
      else if (!strcmp(token, "mate")) Limits.mate = clamp(v, 1, MAX_PLY);
      else if (!strcmp(token, "perft")) { uci_perft(pos, v); return; }
      else goto invalid;
    }
  }
  if (restricted && !Limits.numSearchmoves) goto invalid;
  uci_process_settings();
  Limits.startTime = now();
  start_thinking(pos, ponderMode);
  return;
invalid:
  puts("info string Invalid go arguments");
  puts("bestmove (none)");
}

static void flip_board(Position *pos)
{
  char fen[128], flipped[140] = "fen ", *s = fen, *out = flipped + 4;
  pos_fen(pos, fen);
  char *ranks[8];
  for (int i = 0; i < 8; i++) {
    ranks[i] = s;
    s += strcspn(s, "/ ");
    *s++ = 0;
  }
  for (int i = 7; i >= 0; i--) {
    for (unsigned char *q = (unsigned char *)ranks[i]; *q; q++)
      *out++ = islower(*q) ? toupper(*q) : tolower(*q);
    *out++ = i ? '/' : ' ';
  }
  *out++ = *s == 'w' ? 'b' : 'w';
  *out++ = ' ';
  s += 2;
  while (*s != ' ') {
    unsigned char c = (unsigned char)*s++;
    *out++ = islower(c) ? toupper(c) : tolower(c);
  }
  if (s[1] != '-') s[2] = s[2] == '6' ? '3' : '6';
  strcpy(out, s);
  if (!position(pos, flipped)) puts("info string Invalid flipped position");
}

static void stop_search(void)
{
  if (!Threads.searching) return;
  LOCK(Threads.lock);
  Threads.stop = true;
  if (Threads.sleeping)
    thread_wake_up(threads_main(), THREAD_RESUME);
  Threads.sleeping = false;
  UNLOCK(Threads.lock);
  thread_wait_until_sleeping(threads_main());
}

// uci_loop() waits for a command from stdin, parses it and calls the
// appropriate function. Also intercepts EOF from stdin to ensure
// gracefully exiting if the GUI dies unexpectedly. When called with some
// command line arguments, e.g. to run 'bench', once the command is
// executed the function returns immediately. In addition to the UCI ones,
// also some additional debug commands are supported.

void uci_loop(int argc, char **argv)
{
  Position pos = {0};
  char *token;

  LOCK_INIT(Threads.lock);

  // Threads.searching is only read and set by the UI thread.
  // The UI thread uses it to know whether it must still call
  // thread_wait_until_sleeping() on the main search thread.
  // (This is important for our native Windows threading implementation.)
  Threads.searching = false;

  // Threads.sleeping is set by the main search thread if it has run
  // out of work but must wait for a "stop" or "ponderhit" command from
  // the GUI to arrive before being allowed to output "bestmove". The main
  // thread will then go to sleep and has to be waken up by the UI thread.
  // This variable must be accessed only after acquiring Threads.lock.
  Threads.sleeping = false;

  // 100 plies of repetition history, a rolling 100-ply input ring and
  // independent scratch space for perft, including unusually deep tests.
  pos.stackAllocation = calloc(1, 63 + (MAX_PLY + 220) * sizeof(Stack));
  pos.stack = (Stack *)(((uintptr_t)pos.stackAllocation + 0x3f) & ~(uintptr_t)0x3f);
  pos.moveList = calloc((MAX_PLY + 2) * MAX_MOVES, sizeof(ExtMove));

  size_t buf_size = 1;
  for (int i = 1; i < argc; i++)
    buf_size += strlen(argv[i]) + 1;

  if (buf_size < 1024) buf_size = 1024;

  char *cmd = malloc(buf_size);

  cmd[0] = 0;
  for (int i = 1; i < argc; i++) {
    strcat(cmd, argv[i]);
    strcat(cmd, " ");
  }

  char initial[] = "startpos";
  position(&pos, initial);

  do {
    if (argc == 1 && getline(&cmd, &buf_size, stdin) <= 0)
      strcpy(cmd, "quit");
    size_t n = strlen(cmd);
    while (n && isspace((unsigned char)cmd[n-1])) cmd[--n] = 0;
    uci_log_input(cmd);
    char *str = cmd;
    token = next_token(&str);
    if (!token) token = "";
    str += strspn(str, " \t");

    if (!strcmp(token, "quit") || !strcmp(token, "stop")) {
      stop_search();
    } else if (!strcmp(token, "ponderhit")) {
      LOCK(Threads.lock);
      Threads.ponder = false;
      if (Threads.stopOnPonderhit || Threads.sleeping)
        Threads.stop = true;
      if (Threads.sleeping)
        thread_wake_up(threads_main(), THREAD_RESUME);
      Threads.sleeping = false;
      UNLOCK(Threads.lock);
    } else if (!strcmp(token, "uci")) {
      flockfile(stdout);
      printf("id name ");
      print_engine_info(true);
      printf("\n");
      print_options();
      puts("uciok");
      fflush(stdout);
      funlockfile(stdout);
    } else if (!strcmp(token, "isready")) {
      // The UCI ping must remain responsive during infinite analysis.
      if (!Threads.searching) uci_process_settings();
      puts("readyok");
    } else if (*token && *token != '#') {
      // Reconfiguration and board changes must never overlap a search.
      stop_search();
      if (!strcmp(token, "ucinewgame")) {
        uci_process_settings();
        search_clear();
      } else if (!strcmp(token, "go")) go(&pos, str);
      else if (!strcmp(token, "position")) {
        if (!position(&pos, str)) puts("info string Invalid position");
      } else if (!strcmp(token, "setoption")) setoption(str);
      else if (!strcmp(token, "bench")) benchmark(&pos, str);
      else if (!strcmp(token, "speedtest") || !strcmp(token, "benchmark")) speedtest(&pos, str);
      else if (!strcmp(token, "d")) print_pos(&pos);
      else if (!strcmp(token, "eval")) uci_eval(&pos);
      else if (!strcmp(token, "flip")) flip_board(&pos);
      else if (!strcmp(token, "perft")) {
        uint64_t depth;
        if (number(str, MAX_PLY, &depth)) uci_perft(&pos, (int)depth);
        else puts("info string Invalid perft depth");
      } else if (!strcmp(token, "compiler")) print_compiler_info();
#ifdef NNUE
      else if (!strcmp(token, "export_net")) {
        uci_process_settings();
        nnue_export_net(*str ? str : NULL);
      }
#endif
      else if (!strcmp(token, "help") || !strcmp(token, "--help")
               || !strcmp(token, "license") || !strcmp(token, "--license"))
        puts("Cerebrum, a GPLv3 UCI chess engine. See README.md and LICENSE.\n"
             "Commands: uci, isready, setoption, ucinewgame, position, go, stop, ponderhit, quit,\n"
             "d, eval, flip, compiler, bench, speedtest, go perft <depth>, export_net [path].");
      else printf("Unknown command: '%s%s%s'. Type help for more information.\n",
                  token, *str ? " " : "", str);
    }
    fflush(stdout);
  } while (argc == 1 && strcmp(token, "quit") != 0);

  if (Threads.searching)
    thread_wait_until_sleeping(threads_main());

  free(cmd);
  free(pos.stackAllocation);
  free(pos.moveList);

  LOCK_DESTROY(Threads.lock);
}


// uci_value() converts a Value to a string suitable for use with the UCI
// protocol specification:
//
// cp <x>    The score from the engine's point of view in centipawns.
// mate <y>  Mate in y moves, not plies. If the engine is getting mated
//           use negative values for y.

char *uci_value(char *str, Value v)
{
  if (abs(v) < VALUE_MATE_IN_MAX_PLY)
    sprintf(str, "cp %d", v * 100 / PawnValueEg);
  else
    sprintf(str, "mate %d",
                 (v > 0 ? VALUE_MATE - v + 1 : -VALUE_MATE - v) / 2);

  return str;
}


// uci_square() converts a Square to a string in algebraic notation
// (g1, a7, etc.)

char *uci_square(char *str, Square s)
{
  str[0] = 'a' + file_of(s);
  str[1] = '1' + rank_of(s);
  str[2] = 0;

  return str;
}


// uci_move() converts a Move to a string in coordinate notation (g1f3,
// a7a8q). The only special case is castling, where we print in the e1g1
// notation in normal chess mode, and in e1h1 notation in chess960 mode.
// Internally all castling moves are always encoded as 'king captures rook'.

char *uci_move(char *str, Move m, int chess960)
{
  char buf1[8], buf2[8];
  Square from = from_sq(m);
  Square to = to_sq(m);

  if (m == 0)
    return "(none)";

  if (m == MOVE_NULL)
    return "0000";

  if (type_of_m(m) == CASTLING && !chess960)
    to = make_square(to > from ? FILE_G : FILE_C, rank_of(from));

  strcat(strcpy(str, uci_square(buf1, from)), uci_square(buf2, to));

  if (type_of_m(m) == PROMOTION) {
    str[strlen(str) + 1] = 0;
    str[strlen(str)] = " pnbrqk"[promotion_type(m)];
  }

  return str;
}


// uci_to_move() converts a string representing a move in coordinate
// notation (g1f3, a7a8q) to the corresponding legal Move, if any.

Move uci_to_move(const Position *pos, char *str)
{
  if (strlen(str) == 5) // Junior could send promotion piece in uppercase
    str[4] = tolower((unsigned char)str[4]);

  ExtMove list[MAX_MOVES];
  ExtMove *last = generate_legal(pos, list);

  char buf[16];

  for (ExtMove *m = list; m < last; m++)
    if (strcmp(str, uci_move(buf, m->move, pos->chess960)) == 0)
      return m->move;

  return 0;
}
