#ifndef CLIENT_H
#define CLIENT_H

#include "common.h"

/*
 * Ce primeste fiecare thread de client de la main():
 *   fd - socket-ul conexiunii acceptate
 *   ip - adresa IP a celui care s-a conectat (de ex. VM-ul colegului)
 */
typedef struct ClientArg
{
    int fd;
    char ip[INET_ADDRSTRLEN];
} ClientArg;

void *client_thread(void *arg);

#endif
