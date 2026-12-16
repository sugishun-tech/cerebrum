// SPDX-License-Identifier: GPL-3.0-or-later
#include "params.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>

bool extended_mode;
Parameters tuning = {
#ifdef FROZEN
#define P(k,d,l,h,r,g,t) .k = FIXED_##k,
#else
#define P(k,d,l,h,r,g,t) .k = d,
#endif
#include "params.def"
#undef P
};

typedef struct {
  const char *key;
  int *ptr, def, lo, hi, radius;
  const char *group, *desc;
} Record;
static Record registry[] = {
#define P(k,d,l,h,r,g,t) {#k,&tuning.k,d,l,h,r,#g,t},
#include "params.def"
#undef P
};
#define FOR_PARAMS for(Record *p = registry; p < registry + sizeof registry/sizeof *registry; ++p)

void params_uci(void) {
#ifndef FROZEN
  FOR_PARAMS
    printf("option name Cerebrum.%s type spin default %d min %d max %d\n",
           p->key,*p->ptr,p->lo,p->hi);
#endif
}

bool params_set(const char *key,const char *val) {
  if (!key || !val) return false;
  if (!strncasecmp(key,"Cerebrum.",9)) key+=9;
  FOR_PARAMS if (!strcasecmp(key,p->key)) {
    char *end;
    errno=0;
    long v=strtol(val,&end,10);
    if (errno || end==val || *end || v<p->lo || v>p->hi) return false;
#ifdef FROZEN
    return v==*p->ptr;
#else
    *p->ptr=(int)v;
    return true;
#endif
  }
  return false;
}
static char *strip(char *s) {
  while (isspace((unsigned char)*s)) s++;
  char *end=s+strlen(s);
  while (end>s && isspace((unsigned char)end[-1])) *--end=0;
  return s;
}
static bool assignment(char *s) {
  char *eq=strchr(s,'=');
  if (!eq) return false;
  *eq++=0;
  return params_set(strip(s),strip(eq));
}
static void load(const char *path) {
  FILE *f=fopen(path,"r");
  if (!f) { perror(path); exit(2); }
  char line[4096];
  int n=0;
  while(fgets(line,sizeof line,f)) {
    n++;
    char *comment=strchr(line,'#');
    if (comment) *comment=0;
    char *s=strip(line);
    if (*s && !assignment(s)) {
      fprintf(stderr,"%s:%d: invalid parameter, range or frozen value: %s\n",path,n,s);
      exit(2);
    }
  }
  if(ferror(f)) {perror(path); exit(2);}
  fclose(f);
}
void params_cli(int *argc,char **argv) {
  int i=1;
  for (;i<*argc;i++) {
    const char *s=argv[i];
    if (!strcmp(s,"--extended")) extended_mode=true;
    else if (!strcmp(s,"--dump-config")) {
      FOR_PARAMS printf("%s = %d\n",p->key,*p->ptr);
      exit(0);
    } else if (!strcmp(s,"--emit-header")) {
      FOR_PARAMS printf("#define FIXED_%s %d\n",p->key,*p->ptr);
      exit(0);
    } else if (!strcmp(s,"--list-params")) {
      puts("[");
      FOR_PARAMS printf("%s{\"name\":\"%s\",\"default\":%d,\"min\":%d,\"max\":%d,"
        "\"step\":1,\"radius\":%d,\"group\":\"%s\",\"description\":\"%s\"}\n",
        p==registry?"":",",p->key,p->def,p->lo,p->hi,p->radius,p->group,p->desc);
      puts("]");
      exit(0);
    } else if (!strcmp(s,"--config") || !strcmp(s,"--validate-config") || !strcmp(s,"--set")) {
      if (++i>=*argc) {fprintf(stderr,"Missing argument for %s\n",s);exit(2);}
      if (!strcmp(s,"--set")) {
        if(!assignment(argv[i])) {fprintf(stderr,"Invalid assignment for %s\n",argv[i]);exit(2);}
      } else {
        load(argv[i]);
        if (!strcmp(s,"--validate-config")) {puts("OK");exit(0);}
      }
    } else if (!strcmp(s,"--license")) break;
    else if (!strcmp(s,"--help")) {
      puts("cerebrum [--extended] [--config FILE] [--set KEY=INT] [UCI command]\n"
           "  --dump-config | --list-params | --validate-config FILE | --emit-header");
      exit(0);
    } else if (!strncmp(s,"--",2)) {fprintf(stderr,"Unknown flag: %s\n",s);exit(2);}
    else break;
  }
  memmove(argv+1,argv+i,(*argc-i+1)*sizeof *argv);
  *argc-=i-1;
}
