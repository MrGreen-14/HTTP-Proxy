#include "common.h"
#include "parser.h"
#include "headers.h"
#include "intercept.h"

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;

static int intercept_on = 1;
static Message *pending = NULL;
static const char *pending_kind = "";
static const char *pending_client = "";
static long long pending_body = 0;
static time_t pending_deadline = 0;
static unsigned long pending_seq = 0;
static int decision = 0;

static int waiting = 0;
static unsigned long seq_counter = 0;
static unsigned long rev = 0;
static unsigned long gen = 0;


static void print_message(const char *kind, const char *client, const Message *m, long long body_len)
{
    printf("\n---- %s oprita (client %s) ----\n", kind, client);
    printf("%s\n", m->first);

    for (int i = 0; i < m->count; i++)
    {
        printf("%s: %s\n", m->headers[i].nume, m->headers[i].value);
    }

    printf("[body: %lld octeti]\n", body_len);
}


static int decide_locked(int choice)
{
    if (pending == NULL || decision != 0)
    {
        return -1;
    }

    decision = choice;
    gen++;
    pthread_cond_broadcast(&cv);
    return 0;
}

static void set_on_locked(int on)
{
    intercept_on = on ? 1 : 0;
    gen++;

    if (!intercept_on)
    {
        decide_locked(CHOICE_FORWARD);
    }
}


static int valid_header(const char *name, const char *value)
{
    if (name[0] == '\0' || strpbrk(name, " \t\r\n:") != NULL)
    {
        return 0;
    }
    if (strpbrk(value, "\r\n") != NULL)
    {
        return 0;
    }
    return 1;
}

static int set_locked(const char *name, const char *value)
{
    if (pending == NULL || decision != 0)
    {
        return -1;
    }
    if (!valid_header(name, value) || set_header(pending, name, value) < 0)
    {
        return -2;
    }

    rev++;
    gen++;
    return 0;
}

static int del_locked(const char *name)
{
    if (pending == NULL || decision != 0)
    {
        return -1;
    }
    if (remove_header(pending, name) == 0)
    {
        return -3;
    }

    rev++;
    gen++;
    return 0;
}


int intercept(const char *kind, const char *client, Message *m, long long body_len)
{
    pthread_mutex_lock(&mu);
    waiting++;
    gen++;
    pthread_mutex_unlock(&mu);

    pthread_mutex_lock(&gate);
    pthread_mutex_lock(&mu);
    waiting--;
    gen++;

    if (!intercept_on)
    {
        pthread_mutex_unlock(&mu);
        pthread_mutex_unlock(&gate);
        return DEC_PASSTHROUGH;
    }

    int timed_out = 0;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += TIMEOUT_SEC;

    pending = m;
    pending_kind = kind;
    pending_client = client != NULL ? client : "?";
    pending_body = body_len;
    pending_deadline = ts.tv_sec;
    pending_seq = ++seq_counter;
    decision = 0;
    gen++;

    print_message(kind, pending_client, m, body_len);
    printf("f = forward, d = drop, set Nume: valoare, del Nume, show, off\n> ");
    fflush(stdout);

    while (decision == 0)
    {
        int rc = pthread_cond_timedwait(&cv, &mu, &ts);

        if (rc == ETIMEDOUT && decision == 0)
        {
            decision = CHOICE_FORWARD;
            timed_out = 1;
            gen++;
            printf("\n(%d s fara decizie: mesajul este trimis automat)\n", TIMEOUT_SEC);
        }
    }

    int d = decision;
    pending = NULL;
    gen++;

    pthread_mutex_unlock(&mu);
    pthread_mutex_unlock(&gate);

    if (d == CHOICE_DROP)
    {
        return DEC_DROP;
    }
    return timed_out ? DEC_TIMEOUT : DEC_FORWARD;
}

const char *intercept_decision_name(int dec)
{
    switch (dec)
    {
        case DEC_DROP:        return "drop";
        case DEC_FORWARD:     return "forward";
        case DEC_TIMEOUT:     return "timeout";
        case DEC_PASSTHROUGH: return "passthrough";
        default:              return "necunoscut";
    }
}



void intercept_snapshot(InterceptSnapshot *s)
{
    pthread_mutex_lock(&mu);

    s->on = intercept_on;
    s->waiting = waiting;
    s->gen = gen;
    s->rev = rev;
    s->seq = pending_seq;
    s->has_pending = (pending != NULL && decision == 0);
    s->kind[0] = '\0';
    s->client[0] = '\0';
    s->body_len = 0;
    s->remaining = 0;
    s->msg.count = 0;
    s->msg.first[0] = '\0';

    if (s->has_pending)
    {
        long left = (long)(pending_deadline - time(NULL));

        snprintf(s->kind, sizeof s->kind, "%s", pending_kind);
        snprintf(s->client, sizeof s->client, "%s", pending_client);
        s->body_len = pending_body;
        s->remaining = left > 0 ? left : 0;
        s->msg = *pending;
    }

    pthread_mutex_unlock(&mu);
}

void intercept_set_on(int on)
{
    pthread_mutex_lock(&mu);
    int had_pending = (pending != NULL && decision == 0);
    set_on_locked(on);
    printf("\n[web] Interceptare %s\n", on ? "PORNITA" : "OPRITA");
    if (!on && had_pending)
    {
        printf("[web] Mesajul care astepta a fost trimis mai departe (forward)\n");
    }
    fflush(stdout);
    pthread_mutex_unlock(&mu);
}


int intercept_decide(unsigned long seq, int choice)
{
    int rc;

    pthread_mutex_lock(&mu);
    rc = (pending != NULL && seq == pending_seq) ? decide_locked(choice) : -1;
    if (rc == 0)
    {
        printf("\n[web] %s pe %s (client %s)\n",
               choice == CHOICE_DROP ? "Drop" : "Forward", pending_kind, pending_client);
        fflush(stdout);
    }
    pthread_mutex_unlock(&mu);
    return rc;
}

int intercept_edit_set(unsigned long seq, const char *name, const char *value)
{
    int rc;

    pthread_mutex_lock(&mu);
    rc = (pending != NULL && seq == pending_seq) ? set_locked(name, value) : -1;
    if (rc == 0)
    {
        printf("\n[web] set %s: %s\n", name, value);
        print_message(pending_kind, pending_client, pending, pending_body);
        printf("> ");
        fflush(stdout);
    }
    pthread_mutex_unlock(&mu);
    return rc;
}

int intercept_edit_del(unsigned long seq, const char *name)
{
    int rc;

    pthread_mutex_lock(&mu);
    rc = (pending != NULL && seq == pending_seq) ? del_locked(name) : -1;
    if (rc == 0)
    {
        printf("\n[web] del %s\n", name);
        print_message(pending_kind, pending_client, pending, pending_body);
        printf("> ");
        fflush(stdout);
    }
    pthread_mutex_unlock(&mu);
    return rc;
}



void *console_thread(void *unused)
{
    (void)unused;
    char line[1024];

    while (fgets(line, sizeof line, stdin) != NULL)
    {
        line[strcspn(line, "\r\n")] = '\0';

        pthread_mutex_lock(&mu);

        if (strcmp(line, "on") == 0)
        {
            set_on_locked(1);
            printf("Interceptare PORNITA\n");
        }
        else if (strcmp(line, "off") == 0)
        {
            set_on_locked(0);
            printf("Interceptare OPRITA\n");
        }
        else if (pending == NULL)
        {
            if (line[0] != '\0')
            {
                printf("Niciun mesaj nu asteapta o decizie acum.\n");
            }
        }
        else if (strcmp(line, "f") == 0 || strcmp(line, "forward") == 0)
        {
            decide_locked(CHOICE_FORWARD);
        }
        else if (strcmp(line, "d") == 0 || strcmp(line, "drop") == 0)
        {
            decide_locked(CHOICE_DROP);
        }
        else if (strcmp(line, "show") == 0)
        {
            print_message(pending_kind, pending_client, pending, pending_body);
        }
        else if (strncmp(line, "set ", 4) == 0)
        {
            Header h;

            if (parse_header_line(line + 4, &h) == 0 &&
                set_locked(h.nume, h.value) == 0)
            {
                print_message(pending_kind, pending_client, pending, pending_body);
            }
            else
            {
                printf("Format: set Nume: valoare\n");
            }
        }
        else if (strncmp(line, "del ", 4) == 0)
        {
            char *nume = trim(line + 4);

            if (del_locked(nume) == 0)
            {
                print_message(pending_kind, pending_client, pending, pending_body);
            }
            else
            {
                printf("Header inexistent: %s\n", nume);
            }
        }
        else
        {
            printf("Comanda necunoscuta.\n");
        }

        fflush(stdout);
        pthread_mutex_unlock(&mu);
    }

    pthread_mutex_lock(&mu);
    set_on_locked(0);
    printf("Intrarea standard s-a inchis: interceptarea este oprita\n");
    pthread_mutex_unlock(&mu);

    return NULL;
}
