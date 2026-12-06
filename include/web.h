#ifndef WEB_H
#define WEB_H

/* Spune paginii pe ce adresa asculta proxy-ul, ca sa o afiseze.
   addrs = adresele IPv4 ale masinii, separate prin ", " (pentru 0.0.0.0). */
void web_set_info(const char *proxy_ip, int proxy_port, const char *addrs);

int web_start(int port, const char *ui_path, const char *history_path);

#endif
