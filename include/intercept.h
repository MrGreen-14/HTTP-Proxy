#ifndef INTERCEPT_H
#define INTERCEPT_H

#include "common.h"

/* ce intoarce intercept() catre client.c */
#define DEC_FORWARD     1
#define DEC_DROP        2
#define DEC_TIMEOUT     3
#define DEC_PASSTHROUGH 4

/* alegerile posibile pentru un mesaj oprit */
#define CHOICE_FORWARD  1
#define CHOICE_DROP     2

/* poza starii, luata atomic, pentru interfata web */
typedef struct InterceptSnapshot
{
    int on;                 /* interceptarea e pornita? */
    int waiting;            /* cate mesaje asteapta la rand */
    int has_pending;        /* exista un mesaj oprit care asteapta decizia? */
    unsigned long gen;      /* creste la orice schimbare (ordonarea starilor) */
    unsigned long seq;      /* identitatea mesajului oprit */
    unsigned long rev;      /* creste la fiecare editare de header */
    char kind[16];          /* "CERERE" sau "RASPUNS" */
    long long body_len;
    long remaining;         /* secunde pana la trimiterea automata */
    Message msg;            /* copie a mesajului oprit */
} InterceptSnapshot;

int intercept(const char *kind, Message *m, long long body_len);
const char *intercept_decision_name(int dec);
void *console_thread(void *unused);

void intercept_snapshot(InterceptSnapshot *s);
void intercept_set_on(int on);

/* 0 = ok, -1 = mesajul nu mai asteapta / s-a schimbat,
   -2 = header invalid, -3 = header inexistent */
int intercept_decide(unsigned long seq, int choice);
int intercept_edit_set(unsigned long seq, const char *name, const char *value);
int intercept_edit_del(unsigned long seq, const char *name);

#endif
