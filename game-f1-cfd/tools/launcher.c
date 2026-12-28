/*
 * F1 3GHz — CFD :: lançador executável (Windows .exe / Linux p/ teste)
 * --------------------------------------------------------------------
 * Sobe um servidor HTTP local (127.0.0.1) servindo o jogo WebGL que está
 * EMBUTIDO neste executável (arquivos gerados por tools/build_exe.py em
 * embedded.h) e abre o navegador em tela cheia. É o build jogável do jogo:
 * física Assetto-style, colisão BeamNG, CFD em tempo real, pistas/carros
 * reais modelados à mão. (O projeto Unreal 5 com Path Tracing está em
 * ../unreal/ — ver README-UNREAL.md.)
 *
 * Compilar (Windows):
 *   zig cc -O2 -target x86_64-windows-gnu -o F1-3GHz-CFD.exe launcher.c -lws2_32 -lshell32
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  #include <winsock2.h>
  #include <shellapi.h>
  #pragma comment(lib, "ws2_32.lib")
  #pragma comment(lib, "shell32.lib")
#else
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  typedef int SOCKET;
  #define INVALID_SOCKET (-1)
  #define SOCKET_ERROR (-1)
  #define closesocket close
#endif

typedef struct { const char *path; const unsigned char *data; size_t len; const char *mime; } FileEntry;
#include "embedded.h"   /* gerado por build_exe.py: static const FileEntry FILES[] */

static int send_all(SOCKET s, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n = send(s, buf + sent, (int)(len - sent), 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static const FileEntry *find_file(const char *path) {
    if (strcmp(path, "/") == 0) path = "/index.html";
    for (size_t i = 0; i < FILE_COUNT; i++)
        if (strcmp(FILES[i].path, path) == 0) return &FILES[i];
    return NULL;
}

static void handle_client(SOCKET c) {
    char req[16384];
    size_t got = 0;
    while (got < sizeof(req) - 1) {
        int n = recv(c, req + got, (int)(sizeof(req) - 1 - got), 0);
        if (n <= 0) break;
        got += (size_t)n;
        req[got] = '\0';
        if (strstr(req, "\r\n\r\n")) break;
    }
    req[got] = '\0';
    char path[1024] = "/";
    if (sscanf(req, "%*s %1023s", path) != 1) { closesocket(c); return; }
    char *q = strchr(path, '?'); if (q) *q = '\0';
    const FileEntry *f = find_file(path);
    char header[1024];
    if (!f) {
        const char *body = "404 - arquivo nao encontrado";
        int m = snprintf(header, sizeof(header),
            "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
            strlen(body));
        send_all(c, header, (size_t)m);
        send_all(c, body, strlen(body));
    } else {
        int m = snprintf(header, sizeof(header),
            "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
            f->mime, f->len);
        send_all(c, header, (size_t)m);
        send_all(c, (const char *)f->data, f->len);
    }
    closesocket(c);
}

int main(void) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2,2), &wsa) != 0) { printf("Erro Winsock.\n"); return 1; }
#endif
    SOCKET srv = INVALID_SOCKET;
    int port = 18765;
    for (int tries = 0; tries < 100 && srv == INVALID_SOCKET; tries++, port++) {
        srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (srv == INVALID_SOCKET) break;
        int reuse = 1;
        setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof(reuse));
        struct sockaddr_in addr; memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((unsigned short)port);
#ifdef _WIN32
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#else
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#endif
        if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(srv, 16) != 0) {
            closesocket(srv); srv = INVALID_SOCKET;
        }
    }
    if (srv == INVALID_SOCKET) { printf("Nao consegui abrir a porta local.\n"); return 1; }
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/", port);
    printf("==========================================================\n");
    printf("  F1 3GHz - CFD  (jogo embutido neste .exe)\n");
    printf("  Abrindo o navegador em: %s\n", url);
    printf("  Se nao abrir sozinho, copie o endereco acima.\n");
    printf("  Feche esta janela para encerrar o jogo.\n");
    printf("==========================================================\n");
    fflush(stdout);
#ifdef _WIN32
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#else
    { char cmd[256]; snprintf(cmd, sizeof(cmd), "(xdg-open '%s' >/dev/null 2>&1 &)", url); (void)system(cmd); }
#endif
    for (;;) {
        SOCKET c = accept(srv, NULL, NULL);
        if (c == INVALID_SOCKET) break;
        handle_client(c);
    }
    closesocket(srv);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
