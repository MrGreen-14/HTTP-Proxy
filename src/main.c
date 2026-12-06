#include "common.h"
#include <getopt.h>
#include "intercept.h"
#include "client.h"
#include "history.h"
#include "net.h"
#include "web.h"

#define DEFAULT_IP       "127.0.0.1"
#define DEFAULT_PORT     8080
#define DEFAULT_WEB_PORT 8081
#define MAX_ALLOW        16

/* Lista IP-urilor care au voie sa foloseasca proxy-ul (--allow).
   Goala = oricine ajunge la portul proxy-ului. */
static char allow_list[MAX_ALLOW][INET_ADDRSTRLEN];
static int allow_count = 0;

static void usage(const char *prog)
{
    printf("Folosire: %s [--ip ADRESA] [--port N] [--web-port N] [--allow IP1,IP2]\n"
           "  --ip        adresa pe care asculta proxy-ul (implicit %s)\n"
           "              0.0.0.0 = accepta conexiuni din retea (de pe alt calculator)\n"
           "  --port      portul proxy-ului (implicit %d)\n"
           "  --web-port  portul paginii de control, doar pe 127.0.0.1 (implicit %d)\n"
           "  --allow     doar aceste IP-uri pot folosi proxy-ul (ex. 192.168.1.20)\n"
           "Exemplu: %s --ip 0.0.0.0 --port 8080 --allow 192.168.1.20\n",
           prog, DEFAULT_IP, DEFAULT_PORT, DEFAULT_WEB_PORT, prog);
}

/* "8080" -> 8080; -1 daca nu e un port valid (1..65535) */
static int parse_port(const char *s)
{
    char *end;
    long v;

    errno = 0;
    v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < 1 || v > 65535)
    {
        return -1;
    }
    return (int)v;
}

/* "1.2.3.4,5.6.7.8" -> allow_list; -1 la un IP invalid */
static int parse_allow(const char *s)
{
    char copy[512];
    char *save = NULL;

    snprintf(copy, sizeof copy, "%s", s);
    for (char *tok = strtok_r(copy, ",", &save); tok != NULL; tok = strtok_r(NULL, ",", &save))
    {
        struct in_addr a;

        while (*tok == ' ')
        {
            tok++;
        }
        if (allow_count >= MAX_ALLOW || inet_pton(AF_INET, tok, &a) != 1)
        {
            fprintf(stderr, "Eroare: IP invalid in --allow: %s\n", tok);
            return -1;
        }
        snprintf(allow_list[allow_count++], INET_ADDRSTRLEN, "%s", tok);
    }
    return 0;
}

static int is_allowed(const char *ip)
{
    if (allow_count == 0)
    {
        return 1;
    }
    for (int i = 0; i < allow_count; i++)
    {
        if (strcmp(allow_list[i], ip) == 0)
        {
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *ip = DEFAULT_IP;
    int port = DEFAULT_PORT;
    int web_port = DEFAULT_WEB_PORT;
    struct sockaddr_in addr;
    char addrs[256];
    int opt;

    static const struct option longopts[] = {
        {"ip",       required_argument, NULL, 'i'},
        {"port",     required_argument, NULL, 'p'},
        {"web-port", required_argument, NULL, 'w'},
        {"allow",    required_argument, NULL, 'a'},
        {"help",     no_argument,       NULL, 'h'},
        {NULL, 0, NULL, 0}
    };

    /* ---------- 1. argumentele din linia de comanda ---------- */
    while ((opt = getopt_long(argc, argv, "i:p:w:a:h", longopts, NULL)) != -1)
    {
        switch (opt)
        {
            case 'i':
                ip = optarg;
                break;
            case 'p':
                port = parse_port(optarg);
                if (port < 0)
                {
                    fprintf(stderr, "Eroare: port invalid '%s' (trebuie intre 1 si 65535)\n", optarg);
                    return 1;
                }
                break;
            case 'w':
                web_port = parse_port(optarg);
                if (web_port < 0)
                {
                    fprintf(stderr, "Eroare: port web invalid '%s' (trebuie intre 1 si 65535)\n", optarg);
                    return 1;
                }
                break;
            case 'a':
                if (parse_allow(optarg) < 0)
                {
                    return 1;
                }
                break;
            case 'h':
                usage(argv[0]);
                return 0;
            default:
                usage(argv[0]);
                return 1;
        }
    }
    if (optind < argc)
    {
        fprintf(stderr, "Eroare: argument necunoscut '%s'\n", argv[optind]);
        usage(argv[0]);
        return 1;
    }

    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1)
    {
        fprintf(stderr, "Eroare: adresa IP invalida '%s' (exemplu: 127.0.0.1 sau 0.0.0.0)\n", ip);
        return 1;
    }
    if (port == web_port)
    {
        fprintf(stderr, "Eroare: proxy-ul si pagina de control nu pot folosi acelasi port (%d)\n", port);
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);

    /* ---------- 2. socket-ul proxy-ului ---------- */
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0)
    {
        perror("Eroare la socket");
        return 1;
    }

    int on = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);

    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) < 0)
    {
        if (errno == EADDRINUSE)
        {
            fprintf(stderr, "Eroare: portul %d este deja folosit (alt proxy pornit?). "
                            "Vezi cine il ocupa: ss -ltnp | grep %d\n", port, port);
        }
        else if (errno == EADDRNOTAVAIL)
        {
            fprintf(stderr, "Eroare: adresa %s nu apartine acestui calculator\n", ip);
        }
        else if (errno == EACCES)
        {
            fprintf(stderr, "Eroare: porturile sub 1024 cer drepturi de root; alege alt port\n");
        }
        else
        {
            perror("Eroare la bind");
        }
        return 1;
    }
    if (listen(srv, 64) < 0)
    {
        perror("Eroare la listen");
        return 1;
    }

    local_ipv4_list(addrs, sizeof addrs);

    printf("Proxy pornit pe %s:%d. Interceptare PORNITA.\n", ip, port);
    if (strcmp(ip, "0.0.0.0") == 0)
    {
        printf("ATENTIE: proxy-ul accepta conexiuni din toata reteaua.\n");
        if (allow_count == 0)
        {
            printf("         Oricine iti stie IP-ul il poate folosi. Restrange cu --allow IP_COLEG.\n");
        }
        printf("Colegul seteaza ca proxy HTTP una din adresele: %s, portul %d\n",
               addrs[0] ? addrs : "(nu am gasit nicio interfata de retea)", port);
    }
    if (allow_count > 0)
    {
        printf("IP-uri permise:");
        for (int i = 0; i < allow_count; i++)
        {
            printf(" %s", allow_list[i]);
        }
        printf("\n");
    }

    /* ---------- 3. istoric ---------- */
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

    /* ---------- 4. pagina de control ---------- */
    const char *upath = getenv("PROXY_UI");
    if (upath == NULL)
    {
        upath = "ui/index.html";
    }
    web_set_info(ip, port, addrs);
    if (web_start(web_port, upath, hpath) == 0)
    {
        printf("Interfata web: http://127.0.0.1:%d\n", web_port);
    }
    else
    {
        printf("Atentie: interfata web nu a pornit pe portul %d (port ocupat?)\n", web_port);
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

    /* ---------- 5. bucla de acceptare ---------- */
    for (;;)
    {
        struct sockaddr_in peer;
        socklen_t plen = sizeof peer;
        int cli = accept(srv, (struct sockaddr *)&peer, &plen);

        if (cli < 0)
        {
            perror("Eroare la accept");
            continue;
        }

        ClientArg *arg = malloc(sizeof *arg);
        if (arg == NULL)
        {
            close(cli);
            continue;
        }
        arg->fd = cli;
        inet_ntop(AF_INET, &peer.sin_addr, arg->ip, sizeof arg->ip);

        if (!is_allowed(arg->ip))
        {
            printf("[REFUZAT] conexiune de la %s (nu este in --allow)\n", arg->ip);
            fflush(stdout);
            reply(cli, 403, "IP-ul tau nu are voie sa foloseasca acest proxy\n");
            close(cli);
            free(arg);
            continue;
        }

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
