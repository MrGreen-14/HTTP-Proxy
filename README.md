# HTTP-Proxy

Proxy HTTP interceptor scris în C (thread-uri POSIX), cu pagină de control web.
Proiect la Programarea Sistemelor de Operare (PSO), ATM „Ferdinand I”.

Clientul (browser sau `curl`) trimite cererile prin proxy. Proxy-ul oprește fiecare cerere
și fiecare răspuns, iar tu decizi din pagină: **Trimite**, **Aruncă** sau **editezi headerele**.

## Compilare și pornire

```bash
make
./build/proxy                                        # doar acest calculator (127.0.0.1:8080)
./build/proxy --ip 0.0.0.0 --allow 192.168.1.20      # acces din rețea, doar pentru IP-ul dat
./build/proxy --help
```

| Opțiune | Implicit | Rol |
|---|---|---|
| `--ip` | `127.0.0.1` | adresa pe care ascultă proxy-ul (`0.0.0.0` = din rețea) |
| `--port` | `8080` | portul proxy-ului |
| `--web-port` | `8081` | portul paginii de control (doar pe 127.0.0.1) |
| `--allow` | (oricine) | listă de IP-uri permise, separate prin virgulă |

Pagina de control: `http://127.0.0.1:8081` (fișierul `ui/index.html`).
Istoricul se salvează în `history.jsonl` (variabila `PROXY_HISTORY` îl schimbă).

Pentru două mașini virtuale pe laptopuri diferite: vezi `docs/GHID_RETEA_BRIDGED.md`.

## Structură

```
include/  src/     nucleul: parser, headers, net, build, client, intercept, history, web, main
ui/                pagina de control (index.html)
```

## Limite

Doar HTTP (HTTPS → 501). O singură oprire activă odată; după 60 s fără decizie mesajul pleacă singur.
