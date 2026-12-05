#ifndef WEB_H
#define WEB_H

/* porneste serverul interfetei web pe 127.0.0.1:port (intr-un thread propriu).
   ui_path = fisierul HTML servit la "/", history_path = fisierul de istoric
   scris de history.c. 0 = ok, -1 = eroare */
int web_start(int port, const char *ui_path, const char *history_path);

#endif
