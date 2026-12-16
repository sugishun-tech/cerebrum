/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2008 Tord Romstad (Glaurung author)
  Copyright (C) 2008-2015 Marco Costalba, Joona Kiiski, Tord Romstad
  Copyright (C) 2015-2016 Marco Costalba, Joona Kiiski, Gary Linscott, Tord Romstad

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

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <stdlib.h>
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#ifndef _WIN32
#include <sys/mman.h>
#endif

#include "evaluate.h"
#include "misc.h"
#include "numa.h"
#include "polybook.h"
#include "search.h"
#include "settings.h"
#include "tbprobe.h"
#include "thread.h"
#include "timeman.h"
#include "tt.h"
#include "uci.h"
#include "params.h"

// Debug Log File mirrors the protocol, including asynchronous search output.
// Switching log files happens on the UI thread with search workers parked.
static FILE *debug_log;
#ifdef __GLIBC__
static FILE *terminal;
static bool new_line = true;

static ssize_t log_output(void *stream, const char *data, size_t n)
{
  FILE *dest = stream;
  size_t written = fwrite(data, 1, n, dest);
  fflush(dest);
  for (size_t i = 0; i < written; i++) {
    if (new_line)
      fputs("<< ", debug_log);
    fputc(data[i], debug_log);
    new_line = data[i] == '\n';
  }
  fflush(debug_log);
  return (ssize_t)written;
}
#endif

static void stop_log(void)
{
  if (!debug_log) return;
#ifdef __GLIBC__
  FILE *wrapped = stdout;
  stdout = terminal;
  fclose(wrapped);
#endif
  fclose(debug_log);
  debug_log = NULL;
}

static void on_debug_log(Option *opt)
{
  stop_log();
  if (!opt->valString[0] || !strcmp(opt->valString, "<empty>")) return;
  debug_log = fopen(opt->valString, "a");
  if (!debug_log) {
    printf("info string Cannot open debug log %s\n", opt->valString);
    return;
  }
#ifdef __GLIBC__
  terminal = stdout;
  FILE *wrapped = fopencookie(terminal, "w", (cookie_io_functions_t){ .write = log_output });
  if (!wrapped) {
    fclose(debug_log);
    debug_log = NULL;
    return;
  }
  new_line = true;
  setvbuf(wrapped, NULL, _IOLBF, 0);
  stdout = wrapped;
#endif
}

void uci_log_input(const char *command)
{
  if (!debug_log) return;
  flockfile(stdout);
  fprintf(debug_log, ">> %s\n", command);
  fflush(debug_log);
  funlockfile(stdout);
}

// 'On change' actions, triggered by an option's value change
static void on_clear_hash(Option *opt)
{
  (void)opt;

  if (settings.ttSize)
    search_clear();
}

static void on_hash_size(Option *opt)
{
  delayedSettings.ttSize = opt->value;
}

static bool bind_pending;
static void on_numa(Option *opt)
{
  (void)opt;
  bind_pending = true;
}

#ifdef __linux__
// Parse a Linux cpulist such as 0-3,8. A colon separates NUMA nodes.
static bool cpu_list(const char *s, cpu_set_t *mask)
{
  CPU_ZERO(mask);
  while (*s) {
    char *end;
    if (!isdigit((unsigned char)*s)) return false;
    long first = strtol(s, &end, 10), last = first;
    if (*end == '-') {
      s = end + 1;
      if (!isdigit((unsigned char)*s)) return false;
      last = strtol(s, &end, 10);
    }
    if (last >= CPU_SETSIZE || first > last) return false;
    for (long cpu = first; cpu <= last; cpu++) CPU_SET(cpu, mask);
    if (!*end || *end == '\n') break;
    if (*end != ',' || !end[1]) return false;
    s = end + 1;
  }
  return CPU_COUNT(mask) > 0;
}

static void apply_affinity(const char *policy)
{
  cpu_set_t allowed, nodes[CPU_SETSIZE], used;
  CPU_ZERO(&used);
  if (sched_getaffinity(0, sizeof(allowed), &allowed)) return;
  int count = 0;
  bool automatic = !strcmp(policy, "auto");
  if (automatic || !strcmp(policy, "system") || !strcmp(policy, "hardware")) {
    for (int n = 0; n < CPU_SETSIZE; n++) {
      char path[96], cpus[8192];
      snprintf(path, sizeof(path), "/sys/devices/system/node/node%d/cpulist", n);
      FILE *f = fopen(path, "r");
      if (!f) break;
      bool valid = fgets(cpus, sizeof(cpus), f) && cpu_list(cpus, &nodes[count]);
      fclose(f);
      if (!valid) continue;
      if (strcmp(policy, "hardware"))
        CPU_AND(&nodes[count], &nodes[count], &allowed);
      if (CPU_COUNT(&nodes[count])) count++;
    }
    if (automatic && (count < 2 || Threads.numThreads == 1)) count = 0;
  } else if (strcmp(policy, "none")) {
    char *copy = strdup(policy), *save = NULL, *p;
    bool valid = copy && *copy && *copy != ':' && !strstr(copy, "::")
              && copy[strlen(copy) - 1] != ':';
    for (p = valid ? strtok_r(copy, ":", &save) : NULL; p; p = strtok_r(NULL, ":", &save)) {
      cpu_set_t common;
      if (count == CPU_SETSIZE || !cpu_list(p, &nodes[count])) {
        valid = false;
        break;
      }
      CPU_AND(&common, &nodes[count], &used);
      if (CPU_COUNT(&common)) { valid = false; break; }
      CPU_OR(&used, &used, &nodes[count]);
      count++;
    }
    free(copy);
    if (!valid) {
      puts("info string NumaPolicy: invalid CPU list; keeping previous affinity.");
      return;
    }
  }
  if (!count) nodes[count++] = allowed;
  int assigned[CPU_SETSIZE] = {0};
  for (int i = 0; i < Threads.numThreads; ++i) {
    int least = 0;
    for (int j = 1; j < count; j++)
      if (assigned[j] * CPU_COUNT(&nodes[least]) < assigned[least] * CPU_COUNT(&nodes[j]))
        least = j;
    ++assigned[least];
    if (pthread_setaffinity_np(Threads.pos[i]->nativeThread, sizeof(cpu_set_t), &nodes[least])) {
      puts("info string NumaPolicy: worker affinity unavailable");
      break;
    }
  }
}
#endif

void uci_process_settings(void)
{
  process_delayed_settings();
#ifdef __linux__
  if (bind_pending) apply_affinity(option_string_value(OPT_NUMA));
#endif
  bind_pending = false;
}

static void on_threads(Option *opt)
{
  bind_pending = true;
  delayedSettings.numThreads = opt->value;
}

static void on_tb_path(Option *opt)
{
  TB_init(opt->valString);
}

static void on_large_pages(Option *opt)
{
  delayedSettings.largePages = opt->value;
}

static void on_book_file(Option *opt)
{
  pb_init(&polybook, opt->valString);
}

static void on_book_file2(Option *opt)
{
  pb_init(&polybook2, opt->valString);
}

static void on_best_book_move(Option *opt)
{
  pb_set_best_book_move(opt->value);
}

static void on_book_depth(Option *opt)
{
  pb_set_book_depth(opt->value);
}

#ifdef IS_64BIT
#define MAXHASHMB 33554432
#else
#define MAXHASHMB 2048
#endif

static Option optionsMap[] = {
  { "Contempt", OPT_TYPE_SPIN, 24, -100, 100, NULL, NULL, 0, NULL },
  { "Analysis Contempt", OPT_TYPE_COMBO, 0, 0, 0,
    "Off var Off var White var Black", NULL, 0, NULL },
  { "Threads", OPT_TYPE_SPIN, 1, 1, MAX_THREADS, NULL, on_threads, 0, NULL },
  { "Hash", OPT_TYPE_SPIN, 16, 1, MAXHASHMB, NULL, on_hash_size, 0, NULL },
  { "Clear Hash", OPT_TYPE_BUTTON, 0, 0, 0, NULL, on_clear_hash, 0, NULL },
  { "Ponder", OPT_TYPE_CHECK, 0, 0, 0, NULL, NULL, 0, NULL },
  { "MultiPV", OPT_TYPE_SPIN, 1, 1, 256, NULL, NULL, 0, NULL },
  { "Skill Level", OPT_TYPE_SPIN, 20, 0, 20, NULL, NULL, 0, NULL },
  { "Move Overhead", OPT_TYPE_SPIN, 10, 0, 5000, NULL, NULL, 0, NULL },
  { "Slow Mover", OPT_TYPE_SPIN, 100, 10, 1000, NULL, NULL, 0, NULL },
  { "nodestime", OPT_TYPE_SPIN, 0, 0, 10000, NULL, NULL, 0, NULL },
  { "UCI_AnalyseMode", OPT_TYPE_CHECK, 0, 0, 0, NULL, NULL, 0, NULL },
  { "UCI_Chess960", OPT_TYPE_CHECK, 0, 0, 0, NULL, NULL, 0, NULL },
  { "SyzygyPath", OPT_TYPE_STRING, 0, 0, 0, "<empty>", on_tb_path, 0, NULL },
  { "SyzygyProbeDepth", OPT_TYPE_SPIN, 1, 1, 100, NULL, NULL, 0, NULL },
  { "Syzygy50MoveRule", OPT_TYPE_CHECK, 1, 0, 0, NULL, NULL, 0, NULL },
  { "SyzygyProbeLimit", OPT_TYPE_SPIN, 7, 0, 7, NULL, NULL, 0, NULL },
  { "SyzygyUseDTM", OPT_TYPE_CHECK, 1, 0, 0, NULL, NULL, 0, NULL },
  { "BookFile", OPT_TYPE_STRING, 0, 0, 0, "<empty>", on_book_file, 0, NULL },
  { "BookFile2", OPT_TYPE_STRING, 0, 0, 0, "<empty>", on_book_file2, 0, NULL },
  { "BestBookMove", OPT_TYPE_CHECK, 1, 0, 0, NULL, on_best_book_move, 0, NULL },
  { "BookDepth", OPT_TYPE_SPIN, 255, 1, 255, NULL, on_book_depth, 0, NULL },
#ifdef NNUE
  { "EvalFile", OPT_TYPE_STRING, 0, 0, 0, DefaultEvalFile, NULL, 0, NULL },
#ifndef NNUE_PURE
  { "Use NNUE", OPT_TYPE_COMBO, 0, 0, 0,
    "Hybrid var Hybrid var Pure var Classical", NULL, 0, NULL },
#endif
#endif
  { "LargePages", OPT_TYPE_CHECK, 1, 0, 0, NULL, on_large_pages, 0, NULL },
  { "NumaPolicy", OPT_TYPE_STRING, 0, 0, 0, "auto", on_numa, 0, NULL },
  { "Debug Log File", OPT_TYPE_STRING, 0, 0, 0, "<empty>", on_debug_log, 0, NULL },
  { "UCI_LimitStrength", OPT_TYPE_CHECK, 0, 0, 0, NULL, NULL, 0, NULL },
  { "UCI_Elo", OPT_TYPE_SPIN, 1320, 1320, 3190, NULL, NULL, 0, NULL },
  { "UCI_ShowWDL", OPT_TYPE_CHECK, 0, 0, 0, NULL, NULL, 0, NULL },
  { 0 }
};

// options_init() initializes the UCI options to their hard-coded default
// values.

void options_init()
{
  char *s;
  size_t len;

#ifdef _WIN32
  // Disable the LargePages option if the machine does not support it.
  if (!large_pages_supported())
    optionsMap[OPT_LARGE_PAGES].type = OPT_TYPE_DISABLED;
#endif
#if defined(__linux__) && !defined(MADV_HUGEPAGE)
  optionsMap[OPT_LARGE_PAGES].type = OPT_TYPE_DISABLED;
#endif

  if (sizeof(size_t) < 8) {
    optionsMap[OPT_SYZ_PROBE_LIMIT].def = 5;
    optionsMap[OPT_SYZ_PROBE_LIMIT].maxVal = 5;
  }
  for (Option *opt = optionsMap; opt->name != NULL; opt++) {
    if (opt->type == OPT_TYPE_DISABLED)
      continue;
    switch (opt->type) {
    case OPT_TYPE_CHECK:
    case OPT_TYPE_SPIN:
      opt->value = opt->def;
    case OPT_TYPE_BUTTON:
      break;
    case OPT_TYPE_STRING:
      opt->valString = strdup(opt->defString);
      break;
    case OPT_TYPE_COMBO:
      s = strstr(opt->defString, " var");
      len = strlen(opt->defString) - strlen(s);
      opt->valString = malloc(len + 1);
      strncpy(opt->valString, opt->defString, len);
      opt->valString[len] = 0;
      for (s = opt->valString; *s; s++)
        *s = tolower((unsigned char)*s);
      break;
    }
    if (opt->onChange)
      opt->onChange(opt);
  }
}

void options_free(void)
{
  stop_log();
  for (Option *opt = optionsMap; opt->name != NULL; opt++)
    if (opt->type == OPT_TYPE_STRING || opt->type == OPT_TYPE_COMBO)
      free(opt->valString);
}

static const char *optTypeStr[] = {
  "check", "spin", "button", "string", "combo"
};

// print_options() prints all options in the format required by the
// UCI protocol.

void print_options(void)
{
  static const int order[] = {
    OPT_DEBUG_LOG, OPT_NUMA, OPT_THREADS, OPT_HASH, OPT_CLEAR_HASH, OPT_PONDER,
    OPT_MULTI_PV, OPT_SKILL_LEVEL, OPT_MOVE_OVERHEAD, OPT_NODES_TIME, OPT_CHESS960,
    OPT_LIMIT_STRENGTH, OPT_ELO, OPT_SHOW_WDL, OPT_SYZ_PATH, OPT_SYZ_PROBE_DEPTH,
    OPT_SYZ_50_MOVE, OPT_SYZ_PROBE_LIMIT,
#ifdef NNUE
    OPT_EVAL_FILE,
#endif
    -1,
    OPT_CONTEMPT, OPT_ANALYSIS_CONTEMPT, OPT_SLOW_MOVER, OPT_ANALYSE_MODE,
    OPT_SYZ_USE_DTM, OPT_BOOK_FILE, OPT_BOOK_FILE2, OPT_BOOK_BEST_MOVE,
    OPT_BOOK_DEPTH, OPT_LARGE_PAGES,
#if defined(NNUE) && !defined(NNUE_PURE)
    OPT_USE_NNUE,
#endif
  };
  for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); ++i) {
    if (order[i] == -1) {
      if (!extended_mode) break;
      continue;
    }
    Option *opt = optionsMap + order[i];
    if (opt->type == OPT_TYPE_DISABLED)
      continue;
    printf("option name %s type %s", opt->name, optTypeStr[opt->type]);
    switch (opt->type) {
    case OPT_TYPE_CHECK:
      printf(" default %s", opt->def ? "true" : "false");
      break;
    case OPT_TYPE_SPIN:
      printf(" default %d min %d max %d", opt->def, opt->minVal, opt->maxVal);
    case OPT_TYPE_BUTTON:
      break;
    case OPT_TYPE_STRING:
    case OPT_TYPE_COMBO:
      printf(" default %s", opt->defString);
      break;
    }
    printf("\n");
  }
  if (extended_mode) params_uci();
  fflush(stdout);
}

int option_value(int optIdx)
{
  return optionsMap[optIdx].value;
}

const char *option_string_value(int optIdx)
{
  return optionsMap[optIdx].valString;
}

const char *option_default_string_value(int optIdx)
{
  return optionsMap[optIdx].defString;
}

void option_set_value(int optIdx, int value)
{
  Option *opt = &optionsMap[optIdx];

  opt->value = value;
  if (opt->onChange)
    opt->onChange(opt);
}

// Match a complete advertised "var" rather than accepting a prefix or
// silently replacing the active choice with an unsupported value.
static bool combo_value(const char *spec, const char *value)
{
  size_t len = strlen(value);
  while ((spec = strstr(spec, " var "))) {
    spec += 5;
    const char *next = strstr(spec, " var ");
    size_t n = next ? (size_t)(next - spec) : strlen(spec);
    if (n == len && !strncasecmp(spec, value, n)) return true;
  }
  return false;
}

bool option_set_by_name(char *name, char *value)
{
  for (Option *opt = optionsMap; opt->name != NULL; opt++) {
    if (opt->type == OPT_TYPE_DISABLED)
      continue;
    if (strcasecmp(opt->name, name) == 0) {
      long val;
      char *end;
      switch (opt->type) {
      case OPT_TYPE_CHECK:
        if (strcasecmp(value, "true") == 0)
          opt->value = 1;
        else if (strcasecmp(value, "false") == 0)
          opt->value = 0;
        else
          goto invalid;
        break;
      case OPT_TYPE_SPIN:
        errno = 0;
        val = strtol(value, &end, 10);
        if (errno || *end || end == value || val < opt->minVal || val > opt->maxVal)
          goto invalid;
        if (opt == optionsMap + OPT_NODES_TIME && opt->value != val)
          Time.availableNodes = -1; // previous budget was in different units
        opt->value = (int)val;
        break;
      case OPT_TYPE_BUTTON:
        break;
      case OPT_TYPE_STRING:
      case OPT_TYPE_COMBO: {
        if (opt->type == OPT_TYPE_COMBO && !combo_value(opt->defString, value))
          goto invalid;
        char *copy = strdup(value);
        if (!copy) {
          printf("info string Cannot allocate option %s\n", opt->name);
          return true;
        }
        if (opt->type == OPT_TYPE_COMBO)
          for (char *s = copy; *s; s++)
            *s = tolower((unsigned char)*s);
        free(opt->valString);
        opt->valString = copy;
        break;
      }
      }
      if (opt->onChange)
        opt->onChange(opt);
      return true;
invalid:
      printf("info string Invalid value for %s\n", opt->name);
      return true;
    }
  }

  return false;
}
