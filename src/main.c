#include "common.h"
#include "intercept.h"
#include "client.h"
#include "history.h"
#include "web.h"

#define PROXY_PORT 8080
#define WEB_PORT   8081

int main(void)
{
    signal(SIGPIPE, SIG_IGN);

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0)
    {
        perror("Eroare la socket");
        return 1;
    }

    int on = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(PROXY_PORT);

    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) < 0)
    {
        perror("Eroare la bind");
        return 1;
    }
    if (listen(srv, 64) < 0)
    {
        perror("Eroare la listen");
        return 1;
    }

    printf("Proxy pornit pe 127.0.0.1:%d. Interceptare PORNITA.\n", PROXY_PORT);

    const char *hpath = getenv("PROXY_HISTORY");
    if (hpath == NULL)
    {
        hpath = HISTORY_FILE;
    }
    if (history_open(hpath) == 0)
    {
        printf("Istoric salvat in %s\n", hpath);
    }
    else
    {
        printf("Atentie: nu pot deschide %s; istoricul nu se salveaza\n", hpath);
    }

    const char *upath = getenv("PROXY_UI");
    if (upath == NULL)
    {
        upath = "ui/index.html";
    }
    if (web_start(WEB_PORT, upath, hpath) == 0)
    {
        printf("Interfata web: http://127.0.0.1:%d\n", WEB_PORT);
    }
    else
    {
        printf("Atentie: interfata web nu a pornit pe portul %d\n", WEB_PORT);
    }

    if (isatty(STDIN_FILENO))
    {
        pthread_t ct;

        printf("Comenzi in terminal (optional): f, d, set Nume: valoare, del Nume, show, on, off\n");
        if (pthread_create(&ct, NULL, console_thread, NULL) == 0)
        {
            pthread_detach(ct);
        }
    }
    fflush(stdout);

    for (;;)
    {
        int cli = accept(srv, NULL, NULL);
        if (cli < 0)
        {
            perror("Eroare la accept");
            continue;
        }

        int *arg = malloc(sizeof *arg);
        if (arg == NULL)
        {
            close(cli);
            continue;
        }
        *arg = cli;

        pthread_t t;
        if (pthread_create(&t, NULL, client_thread, arg) != 0)
        {
            perror("Eroare la pthread_create");
            free(arg);
            close(cli);
            continue;
        }
        pthread_detach(t);
    }

    close(srv);
    return 0;
}
