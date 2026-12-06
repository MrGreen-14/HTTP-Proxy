#ifndef INTERCEPT_H
#define INTERCEPT_H

#include "common.h"


#define DEC_FORWARD     1
#define DEC_DROP        2
#define DEC_TIMEOUT     3
#define DEC_PASSTHROUGH 4


#define CHOICE_FORWARD  1
#define CHOICE_DROP     2


typedef struct InterceptSnapshot
{
    int on;                 
    int waiting;            
    int has_pending;        
    unsigned long gen;      
    unsigned long seq;      
    unsigned long rev;      
    char kind[16];          
    char client[INET_ADDRSTRLEN];
    long long body_len;
    long remaining;         
    Message msg;            
} InterceptSnapshot;

int intercept(const char *kind, const char *client, Message *m, long long body_len);
const char *intercept_decision_name(int dec);
void *console_thread(void *unused);

void intercept_snapshot(InterceptSnapshot *s);
void intercept_set_on(int on);


int intercept_decide(unsigned long seq, int choice);
int intercept_edit_set(unsigned long seq, const char *name, const char *value);
int intercept_edit_del(unsigned long seq, const char *name);

#endif
