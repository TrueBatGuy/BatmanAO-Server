// ao_save_min.c — минималка: сохраняет прогресс из PUT и отдаёт в GET.
// Build: sudo apt update && sudo apt install -y build-essential libmicrohttpd-dev
//        gcc -O2 ao_save_min.c -o ao_save_min -lmicrohttpd
// Run:   ./ao_save_min 8385

#define _GNU_SOURCE
#include <microhttpd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#endif

#define MAX_REQ (1024*1024) // 1MB на всякий случай

typedef struct { char* body; size_t len; } Ctx;

static int ensure_dir(const char* p) {
#ifdef _WIN32
    _mkdir(p); return 0;
#else
    return (mkdir(p, 0755) == 0 || errno == EEXIST) ? 0 : -1;
#endif
}

static int write_all(const char* path, const void* data, size_t n) {
    FILE* f = fopen(path, "wb"); if (!f) return -1;
    size_t w = fwrite(data, 1, n, f); fclose(f); return (w == n) ? 0 : -2;
}

static void ip_to_safe(const char* ip, char* out, size_t outsz) {
    size_t j = 0; for (size_t i = 0; ip && ip[i] && j + 1 < outsz; ++i) {
        char c = ip[i]; out[j++] = (c == ':' || c == '/' || c == '\\') ? '_' : c;
    } out[j] = 0;
}

static const char* client_ip(struct MHD_Connection* c, char buf[64]) {
    buf[0] = 0;
#ifndef _WIN32
    const union MHD_ConnectionInfo* ci = MHD_get_connection_info(c, MHD_CONNECTION_INFO_CLIENT_ADDRESS);
    if (ci && ci->client_addr) {
        const struct sockaddr* sa = ci->client_addr;
        if (sa->sa_family == AF_INET) {
            struct sockaddr_in* in = (struct sockaddr_in*)sa;
            inet_ntop(AF_INET, &in->sin_addr, buf, 64);
        }
        else if (sa->sa_family == AF_INET6) {
            struct sockaddr_in6* in6 = (struct sockaddr_in6*)sa;
            inet_ntop(AF_INET6, &in6->sin6_addr, buf, 64);
        }
    }
#endif
    return buf[0] ? buf : NULL;
}

static enum MHD_Result send_json(struct MHD_Connection* c, const char* s, int code) {
    struct MHD_Response* r = MHD_create_response_from_buffer(strlen(s), (void*)s, MHD_RESPMEM_MUST_COPY);
    if (!r) return MHD_NO;
    MHD_add_response_header(r, "Content-Type", "application/json; charset=utf-8");
    MHD_add_response_header(r, "Access-Control-Allow-Origin", "*");
    MHD_add_response_header(r, "Access-Control-Allow-Methods", "GET, POST, PUT, OPTIONS");
    MHD_add_response_header(r, "Access-Control-Allow-Headers", "Content-Type, Accept, Authorization");
    enum MHD_Result out = MHD_queue_response(c, code, r);
    MHD_destroy_response(r); return out;
}

static int parse_user_id_from_path(const char* url, char* out, size_t outsz) {
    // ждём /users/<id>/profile/private, где <id> может быть пустым
    if (strncmp(url, "/users/", 7) != 0) return 0;
    const char* p = url + 7; const char* slash = strstr(p, "/profile/private");
    if (!slash) return 0;
    size_t n = (size_t)(slash - p);
    if (n >= outsz) n = outsz - 1;
    memcpy(out, p, n); out[n] = 0; // может быть ""
    return 1;
}

static enum MHD_Result ahc(void* cls, struct MHD_Connection* c,
    const char* url, const char* method, const char* ver,
    const char* upload, size_t* upsz, void** con_cls)
{
    (void)cls; (void)ver;
    Ctx* ctx = (Ctx*)(*con_cls);
    if (!ctx) { ctx = (Ctx*)calloc(1, sizeof(Ctx)); *con_cls = ctx; return MHD_YES; }

    // CORS preflight
    if (strcmp(method, "OPTIONS") == 0) return send_json(c, "{}", 200);

    // собрать тело
    if ((strcmp(method, "PUT") == 0 || strcmp(method, "POST") == 0) && *upsz) {
        size_t nl = ctx->len + *upsz;
        if (nl > MAX_REQ) return MHD_NO;
        ctx->body = (char*)realloc(ctx->body, nl + 1);
        memcpy(ctx->body + ctx->len, upload, *upsz);
        ctx->len = nl; ctx->body[nl] = 0;
        *upsz = 0;
        return MHD_YES;
    }

    // --- маршруты ---
    // заглушки, чтобы игра не ругалась
    if (strcmp(method, "POST") == 0 && strcmp(url, "/auth/token") == 0)
        return send_json(c, "{\"id\":1,\"token_type\":\"bearer\",\"access_token\":\"x\"}", 200);
    if (strcmp(url, "/store/catalog/general") == 0) return send_json(c, "{\"items\":[]}", 200);
    if (strcmp(url, "/store/offers") == 0)         return send_json(c, "{\"offers\":[]}", 200);
    if (strcmp(url, "/motd") == 0)                 return send_json(c, "{\"text\":\"welcome\"}", 200);
    if (strcmp(url, "/files/netvars.dat") == 0)    return send_json(c, "{\"data\":\"\"}", 200);

    // --- сохранения: /users/<id>/profile/private ---
    char id[128];
    if (parse_user_id_from_path(url, id, sizeof(id))) {
        // где хранить
        char base[256] = "";
        if (id[0]) { // есть id из URL
            snprintf(base, sizeof(base), "data/users/%s", id);
        }
        else {     // id пустой — используем IP
            char ip[64] = { 0 }, safe[64] = { 0 };
            client_ip(c, ip); ip_to_safe(ip, safe, sizeof(safe));
            snprintf(base, sizeof(base), "data/users/%s", safe[0] ? safe : "0");
        }
        // подготовить директории
        ensure_dir("data"); ensure_dir("data/users"); ensure_dir(base);

        // PUT -> пишем файл
        if (strcmp(method, "PUT") == 0) {
            if (!ctx->body || ctx->len == 0) return send_json(c, "{\"error\":\"empty\"}", 400);
            char path[512]; snprintf(path, sizeof(path), "%s/savedata.json", base);
            if (write_all(path, ctx->body, ctx->len) != 0) return send_json(c, "{\"error\":\"write_fail\"}", 500);
            return send_json(c, "{\"ok\":true}", 200);
        }

        // GET -> отдаём файл
        if (strcmp(method, "GET") == 0) {
            char path[512]; snprintf(path, sizeof(path), "%s/savedata.json", base);
            FILE* f = fopen(path, "rb");
            if (!f) return send_json(c, "{}", 200); // если нет — пустой JSON
            fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
            char* buf = (char*)malloc((size_t)sz + 1); fread(buf, 1, (size_t)sz, f); fclose(f); buf[sz] = 0;
            enum MHD_Result r = send_json(c, buf, 200); free(buf); return r;
        }
    }

    // любые inventory — минимальная заглушка (можешь аналогично добавить сохранение)
    if (strstr(url, "/inventory")) {
        if (strcmp(method, "PUT") == 0) return send_json(c, "{\"ok\":true}", 200);
        return send_json(c, "{\"items\":[]}", 200);
    }

    // по умолчанию — 200 OK с пустым JSON (AO любит 200)
    return send_json(c, "{}", 200);
}

static void done(void* cls, struct MHD_Connection* c, void** con_cls, enum MHD_RequestTerminationCode toe) {
    (void)cls; (void)c; (void)toe;
    Ctx* ctx = (Ctx*)(*con_cls); if (ctx) { free(ctx->body); free(ctx); }
}

int main(int argc, char** argv) {
    int port = (argc > 1) ? atoi(argv[1]) : 8385;
    ensure_dir("data"); ensure_dir("data/users");
    struct MHD_Daemon* d = MHD_start_daemon(MHD_USE_SELECT_INTERNALLY, port, NULL, NULL, ahc, NULL,
        MHD_OPTION_NOTIFY_COMPLETED, done, NULL, MHD_OPTION_END);
    if (!d) { fprintf(stderr, "start fail %d\n", port); return 1; }
    printf("ao_save_min listening on 0.0.0.0:%d\n", port);
    for (;;) pause();
    MHD_stop_daemon(d);
    return 0;
}
