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
static bool parse_fen(char *fen, char **input, Square *epTarget)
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
      if (isdigit((unsigned char)p[1])) return false;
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
      // Orthodox castling always uses an e-file king and a corner rook.
      // In Chess960 multiple rooks on one wing are disambiguated by file.
      if (!option_value(OPT_CHESS960) && (k != 4 || (file != 0 && file != 7)))
        return false;
      seen[color][file > k] = true;
    }
  }
  char *ep = fields[3];
  if (strcmp(ep, "-")) {
    if (strlen(ep) != 2 || ep[0] < 'a' || ep[0] > 'h' || ep[1] != (black ? '3' : '6'))
      return false;
    int sq = (ep[1]-'1')*8 + ep[0]-'a', push = black ? 8 : -8;
    *epTarget = sq;
    if (board[sq] || board[sq+push] != (black ? 'P' : 'p') || board[sq-push])
      return false;
  }
  uint64_t half, full;
  if (!number(fields[4], UINT16_MAX - MAX_PLY, &half) || !number(fields[5], 32768, &full))
    return false;
  if (*epTarget && half) return false; // A pawn push resets the halfmove clock.
  int n = snprintf(fen, 128, "%s %s %s %s %s %s", fields[0], fields[1], fields[2],
                   fields[3], fields[4], fields[5]);
  return n > 0 && n < 128;
}

// A GUI normally sends the whole game again with one or two extra plies.
// Save the last *validated* prefix before repetition keys are filtered for
// the search. No pointers into a caller's Stack survive the command.
enum { HISTORY = 100, PREFIX_LIMIT = 16384 };
typedef struct {
  size_t length;
  char fen[128], moves[PREFIX_LIMIT];
  int mode;
  unsigned char board[offsetof(Position, moveList) - offsetof(Position, byTypeBB)];
  unsigned char state[HISTORY][StateSize];
} ReplayPrefix;

bool position(Position *pos, char *str)
{
  char fen[128];
  Square epTarget = 0;
  char *kind = next_token(&str);
  if (!kind) return false;
  if (!strcmp(kind, "fen")) {
    if (!parse_fen(fen, &str, &epTarget)) return false;
  } else if (!strcmp(kind, "startpos")) {
    strcpy(fen, StartFEN);
  } else return false;
  char *moves = next_token(&str);
  if (moves && strcmp(moves, "moves")) return false;

  // The live history is always in slots 0..99. Replay into a separate
  // 100-slot ring above it, reusing perft scratch space while idle. A bad
  // move, even after multiple wraps, cannot overwrite the previous position.
  Stack *ring = pos->stack + HISTORY;
  // pos_set initializes the entire board prefix. Replaying moves needs
  // only a node counter and (for classical builds) the two prefetch
  // pointers beyond it. Avoid clearing the large search tables per line.
  Position trial;
  trial.st = ring;
  atomic_init(&trial.nodes, 0);
  trial.pawnTable = NULL;
  trial.materialTable = NULL;
  static ReplayPrefix last;
  int mode = option_value(OPT_CHESS960);
  size_t length = moves ? strlen(str) : 0;
  bool resume = last.length && length >= last.length && last.mode == mode
              && !strcmp(fen, last.fen) && !memcmp(str, last.moves, last.length)
              && (!str[last.length] || strchr(" \t\r\n", str[last.length]));
  // Tokenization changes the input. Stage only the new part, and commit
  // it together with the board after the final move has been accepted.
  char suffix[PREFIX_LIMIT];
  size_t skip = resume ? last.length : 0;
  bool cache = length && length < PREFIX_LIMIT;
  if (cache && length > skip) memcpy(suffix, str + skip, length - skip);
  if (resume) {
    memcpy((unsigned char *)&trial + offsetof(Position, byTypeBB), last.board, sizeof last.board);
    trial.st = ring + HISTORY - 1;
    memcpy(trial.st, last.state[0], StateSize);
    int n = min(HISTORY - 1, (int)trial.st->pliesFromNull);
    for (int i = 1; i <= n; ++i)
      memcpy(trial.st - i, last.state[i], StateSize);
    pos_set_check_info(&trial);
    str += skip;
  } else {
    pos_set(&trial, fen, mode);
    trial.rootEp = epTarget;
    {
      const Position *pos = &trial; // position.h macros use this local name
      if ((attackers_to(square_of(!stm(), KING)) & pieces_c(stm())) ||
          popcount(checkers()) > 2) return false;
      // A double check needs a discovered slider and two different lines
      // of attack. One move cannot create two pawn/knight attacks.
      Square king = square_of(stm(), KING);
      if (more_than_one(checkers()) &&
          (more_than_one(checkers() & pieces_pp(PAWN, KNIGHT)) ||
           aligned(make_move(lsb(checkers()), msb(checkers())), king)))
        return false;

      // The EP field identifies the previous move, even if no capture is
      // legal and pos_set() has discarded the EP square from the key.
      // Undo the push in the occupancy and check the pawn on its old square
      // separately. Our king could not have been in check before that move.
      if (epTarget) {
        Square to = epTarget ^ 8, from = to ^ 16;
        Bitboard before = pieces() ^ sq_bb(to) ^ sq_bb(from);
        if ((attackers_to_occ(pos, king, before) & pieces_c(!stm()) & ~sq_bb(to)) ||
            (attacks_from_pawn(from, !stm()) & sq_bb(king)))
          return false;
      }
      // Each extra piece (and each extra bishop on the same square color)
      // costs at least one missing pawn. Impossible material can exceed
      // assumptions of the move generator and the classical evaluator.
      for (int side = WHITE; side <= BLACK; side++) {
        Bitboard bishops = pieces_cp(side, BISHOP);
        int promoted = max(0, piece_count(side, QUEEN) - 1)
                     + max(0, piece_count(side, ROOK) - 2)
                     + max(0, piece_count(side, KNIGHT) - 2)
                     + max(0, (int)popcount(bishops & DarkSquares) - 1)
                     + max(0, (int)popcount(bishops & ~DarkSquares) - 1);
        if (promoted + piece_count(side, PAWN) > 8) return false;
      }
    }
  }
  while (moves && (moves = next_token(&str))) {
    Move m = uci_to_move(&trial, moves);
    if (!m || trial.gamePly == UINT16_MAX) {
      printf("info string Invalid move %.16s\n", moves);
      return false;
    }
    trial.rootEp = (from_sq(m) ^ to_sq(m)) == 16 &&
                   type_of_p(trial.board[from_sq(m)]) == PAWN ? to_sq(m) ^ 8 : 0;
    do_move(&trial, m, gives_check(&trial, trial.st, m));
    if (trial.st->rule50 > UINT16_MAX - MAX_PLY) return false;
    trial.gamePly++;
    if (trial.st == ring + HISTORY) {
      memcpy(ring, trial.st, StateSize);
      trial.st = ring;
      pos_set_check_info(&trial);
    }
  }

  // Commit only the reversible history. The search copies at least seven
  // earlier states, so clear missing entries instead of reusing stale keys.
  int n = min((int)trial.st->pliesFromNull, HISTORY - 1);
  memcpy(pos, &trial, offsetof(Position, moveList));
  pos->st = pos->stack + HISTORY - 1;
  int current = (int)(trial.st - ring);
  for (int k = 0; k <= n; k++)
    memcpy(pos->st - k, ring + (current + HISTORY - k) % HISTORY, StateSize);
  for (int k = n + 1; k <= 7; k++)
    memset(pos->st - k, 0, StateSize);
  pos->st->pliesFromNull = n;
  pos_set_check_info(pos);

  if (cache && length != skip) {
    last.mode = mode;
    strcpy(last.fen, fen);
    memcpy(last.moves + skip, suffix, length - skip);
    last.length = length;
    memcpy(last.board, (const unsigned char *)pos + offsetof(Position, byTypeBB), sizeof last.board);
    for (int i = 0; i <= n; ++i)
      memcpy(last.state[i], pos->st - i, StateSize);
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
  if (!kind || strcasecmp(kind, "name")) {
    puts("info string Invalid setoption arguments");
    return;
  }
  char name[256] = "";
  size_t len = 0;
  char *part;
  while ((part = next_token(&str)) && strcasecmp(part, "value")) {
    size_t n = strlen(part);
    if (len + n + 1 >= sizeof(name)) {
      puts("info string Option name too long");
      return;
    }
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

// Finishing the calculation (depth/node/time/mate limit) and the GUI
// authorizing bestmove are separate events. Only stop or ponderhit can
// authorize a held reply. Bench and single-command searches never hold.
static atomic_bool releaseBestmove = true;

void uci_wait_bestmove(Position *pos)
{
  LOCK(Threads.lock);
  if (!releaseBestmove) {
    Threads.stop = true; // park any helper threads at the same limit
    Threads.sleeping = true;
    UNLOCK(Threads.lock);
    thread_wait(pos, &releaseBestmove);
  } else
    UNLOCK(Threads.lock);
}

// Called with Threads.lock held. A release before the search reaches
// thread_wait() is safe because its condition is persistent.
static void release_bestmove(void)
{
  releaseBestmove = true;
  if (Threads.sleeping)
    thread_wake_up(threads_main(), THREAD_RESUME);
  Threads.sleeping = false;
}

static void go(Position *pos, char *str, bool interactive)
{
  bool ponderMode = false, restricted = false, clock = false;
  Limits = (struct LimitsType){ 0 };
  char *token;
  while ((token = next_token(&str))) {
    if (!strcmp(token, "infinite")) Limits.infinite = true;
    else if (!strcmp(token, "ponder")) ponderMode = true;
    else if (!strcmp(token, "searchmoves")) {
      if (restricted) goto invalid;
      restricted = true;
    } else if (restricted && strlen(token) >= 4 && token[0] >= 'a' && token[0] <= 'h'
             && token[1] >= '1' && token[1] <= '8') {
      Move move = uci_to_move(pos, token);
      if (!move || Limits.numSearchmoves == MAX_MOVES) goto invalid;
      Limits.searchmoves[Limits.numSearchmoves++] = move;
    } else {
      char *arg = next_token(&str);
      uint64_t n;
      if (!number(arg, UINT64_MAX, &n)) {
        if (arg && arg[0] == '-' && number(arg + 1, UINT64_MAX, &n)
            && (!strcmp(token, "wtime") || !strcmp(token, "btime")))
          n = 1;
        else goto invalid;
      }
      if (!strcmp(token, "nodes")) { Limits.nodes = n ? n : 1; continue; }
      if (n > INT_MAX) goto invalid;
      int v = (int)n;
      if (!strcmp(token, "wtime") || !strcmp(token, "btime") ||
          !strcmp(token, "winc") || !strcmp(token, "binc") ||
          !strcmp(token, "movestogo")) clock = true;
      if (!strcmp(token, "wtime")) Limits.time[WHITE] = max(v, 1);
      else if (!strcmp(token, "btime")) Limits.time[BLACK] = max(v, 1);
      else if (!strcmp(token, "winc")) Limits.inc[WHITE] = v;
      else if (!strcmp(token, "binc")) Limits.inc[BLACK] = v;
      else if (!strcmp(token, "movestogo")) Limits.movestogo = v;
      else if (!strcmp(token, "depth")) Limits.depth = clamp(v, 1, MAX_PLY);
      else if (!strcmp(token, "movetime")) Limits.movetime = max(1, v);
      else if (!strcmp(token, "mate")) Limits.mate = clamp(v, 1, MAX_PLY);
      else if (!strcmp(token, "perft")) {
        if (v > MAX_PLY || restricted || next_token(&str)) goto invalid;
        uci_perft(pos, v);
        return;
      } else goto invalid;
    }
  }
  if (restricted && !Limits.numSearchmoves) goto invalid;
  // An opponent's clock or an increment alone must not start an
  // accidentally unbounded timed search.
  if (!Limits.time[stm()] && !Limits.depth && !Limits.movetime && !Limits.mate
      && !Limits.nodes && !Limits.infinite && (clock || !interactive))
    goto invalid;
  // Single-command mode has no UCI reader to receive stop or ponderhit.
  if (!interactive && (ponderMode || Limits.infinite)) goto invalid;
  uci_process_settings();
  releaseBestmove = !(ponderMode || Limits.infinite);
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
  // Keep a pinned double push through a round trip, even though its
  // EP square is absent from the repetition key and normal display.
  Square savedEp = ep_square();
  pos->st->epSquare = pos->rootEp;
  pos_fen(pos, fen);
  pos->st->epSquare = savedEp;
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

// UCI_Chess960 selects the wire notation both for searchmoves and for
// outgoing PVs. A GUI may change it after sending the current position.
// Never reinterpret nonstandard live castling rights as corner rooks:
// doing so would also bypass the Chess960 rook-pin legality test.
static void sync_castling_mode(Position *pos)
{
  bool mode = option_value(OPT_CHESS960);
  if (mode == is_chess960()) return;
  if (!mode) {
    for (int side = WHITE; side <= BLACK; ++side)
      for (int wing = KING_SIDE; wing <= QUEEN_SIDE; ++wing) {
        int right = make_castling_right(side, wing);
        Square corner = wing == KING_SIDE ? SQ_H1 : SQ_A1;
        if (can_castle_cr(right) &&
            (square_of(side, KING) != relative_square(side, SQ_E1) ||
             castling_rook_square(right) != relative_square(side, corner))) {
          puts("info string Nonstandard castling rights, changing mode on next position");
          return;
        }
      }
  }
  pos->chess960 = mode;
}

static void stop_search(void)
{
  if (!Threads.searching) return;
  LOCK(Threads.lock);
  Threads.stop = true;
  release_bestmove();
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
  reset_node_clocks();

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

  // Keep 100 repetition states. Replay and perft share the upper slots,
  // since neither can run while the other is active.
  pos.stackAllocation = calloc(1, 63 + (MAX_PLY + 220) * sizeof(Stack));
  pos.stack = (Stack *)(((uintptr_t)pos.stackAllocation + 0x3f) & ~(uintptr_t)0x3f);
  pos.moveList = calloc((MAX_PLY + 2) * MAX_MOVES, sizeof(ExtMove));

  size_t buf_size = 1;
  for (int i = 1; i < argc; i++)
    buf_size += strlen(argv[i]) + 1;

  if (buf_size < 1024) buf_size = 1024;

  char *cmd = malloc(buf_size);
  if (!cmd || !pos.stackAllocation || !pos.moveList) {
    fputs("Cannot allocate UCI position buffers\n", stderr);
    free(cmd);
    free(pos.stackAllocation);
    free(pos.moveList);
    LOCK_DESTROY(Threads.lock);
    return;
  }

  char *end = cmd;
  for (int i = 1; i < argc; i++) {
    size_t length = strlen(argv[i]);
    memcpy(end, argv[i], length);
    end += length;
    *end++ = ' ';
  }
  *end = 0;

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
      if (Threads.searching && Threads.ponder) {
        // Keep the full amount of search in UCI telemetry, but debit
        // only work performed on our own clock. uci_wait_bestmove()
        // acquires this lock before committing the synthetic balance.
        Time.ponderNodes = threads_nodes_searched();
        Threads.ponder = false;
        if (Threads.stopOnPonderhit)
          Threads.stop = true;
        if (!Limits.infinite)
          release_bestmove();
      }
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
    } else if (!strcmp(token, "debug")) {
      // Optional UCI command. Leave any running search undisturbed.
    } else if (!strcmp(token, "ucinewgame")) {
      // Only stop for commands that require an idle engine. Unexpected
      // GUI extensions must not terminate infinite analysis or pondering.
      stop_search();
      uci_process_settings();
      search_clear();
      reset_node_clocks();
    } else if (!strcmp(token, "go")) {
      stop_search();
      go(&pos, str, argc == 1);
    } else if (!strcmp(token, "position")) {
      stop_search();
      if (!position(&pos, str)) puts("info string Invalid position");
    } else if (!strcmp(token, "setoption")) {
      stop_search();
      bool previous = option_value(OPT_CHESS960);
      setoption(str);
      if (previous != option_value(OPT_CHESS960))
        sync_castling_mode(&pos);
    } else if (!strcmp(token, "bench")) {
      stop_search();
      benchmark(&pos, str);
    } else if (!strcmp(token, "speedtest") || !strcmp(token, "benchmark")) {
      stop_search();
      speedtest(&pos, str);
    } else if (!strcmp(token, "d")) {
      stop_search();
      print_pos(&pos);
    } else if (!strcmp(token, "eval")) {
      stop_search();
      uci_eval(&pos);
    } else if (!strcmp(token, "flip")) {
      stop_search();
      flip_board(&pos);
    } else if (!strcmp(token, "perft")) {
      stop_search();
      uint64_t depth;
      if (number(str, MAX_PLY, &depth)) uci_perft(&pos, (int)depth);
      else puts("info string Invalid perft depth");
#ifdef NNUE
    } else if (!strcmp(token, "export_net")) {
      stop_search();
      uci_process_settings();
      nnue_export_net(*str ? str : NULL);
#endif
    } else if (!strcmp(token, "compiler")) {
      print_compiler_info();
    } else if (!strcmp(token, "help") || !strcmp(token, "--help")
               || !strcmp(token, "license") || !strcmp(token, "--license")) {
      puts("Cerebrum, a GPLv3 UCI chess engine. See README.md and LICENSE.\n"
           "Commands: uci, isready, setoption, ucinewgame, position, go, stop, ponderhit, quit,\n"
           "d, eval, flip, compiler, bench, speedtest, go perft <depth>, export_net [path].");
    } else if (*token && *token != '#') {
      printf("info string Unknown command: %.64s\n", token);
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
  // Validate the single candidate as in the TT path. Building the entire
  // move list for every ply dominates long "position ... moves ..." lines.
  size_t length = strlen(str);
  if (length < 4 || length > 5 || str[0] < 'a' || str[0] > 'h'
      || str[1] < '1' || str[1] > '8' || str[2] < 'a' || str[2] > 'h'
      || str[3] < '1' || str[3] > '8') return MOVE_NONE;
  Square from = make_square(str[0] - 'a', str[1] - '1');
  Square to = make_square(str[2] - 'a', str[3] - '1');
  Move m = make_move(from, to);
  if (length == 5) {
    const char *pieces = "nbrq";
    const char *promo = strchr(pieces, tolower((unsigned char)str[4]));
    if (!promo) return MOVE_NONE;
    m = make_promotion(from, to, KNIGHT + (promo - pieces));
  } else if (piece_on(from) == make_piece(stm(), KING)) {
    if (is_chess960() && piece_on(to) == make_piece(stm(), ROOK))
      m = make_castling(from, to);
    else if (!is_chess960() && from == relative_square(stm(), SQ_E1)) {
      if (to == relative_square(stm(), SQ_G1))
        m = make_castling(from, relative_square(stm(), SQ_H1));
      else if (to == relative_square(stm(), SQ_C1))
        m = make_castling(from, relative_square(stm(), SQ_A1));
    }
  } else if (piece_on(from) == make_piece(stm(), PAWN) && ep_square() && to == ep_square())
    m = make_enpassant(from, to);
  return is_pseudo_legal(pos, m) && is_legal(pos, m) ? m : MOVE_NONE;
}
