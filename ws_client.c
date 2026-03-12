#include <stdio.h>
#include <string.h>
#include <libwebsockets.h>

static int websocket_cb(struct lws *wsi,
                        enum lws_callback_reasons reason,
                        void *user, void *in, size_t len)
{
    switch (reason) {
        case LWS_CALLBACK_CLIENT_ESTABLISHED:
            printf("[C CLIENT] Connected!\n");
            lws_callback_on_writable(wsi);
            break;

        case LWS_CALLBACK_CLIENT_RECEIVE:
            printf("[C CLIENT] Received: %.*s\n", (int)len, (char *)in);
            break;

        case LWS_CALLBACK_CLIENT_WRITEABLE: {
            const char *msg = "Hello from C client";
            unsigned char buf[LWS_PRE + 256];
            size_t n = strlen(msg);
            memcpy(&buf[LWS_PRE], msg, n);
            lws_write(wsi, &buf[LWS_PRE], n, LWS_WRITE_TEXT);
            break;
        }

        case LWS_CALLBACK_CLIENT_CONNECTION_ERROR:
            fprintf(stderr, "[C CLIENT] Connection error: %s\n",
                    in ? (char *)in : "unknown");
            break;

        case LWS_CALLBACK_CLOSED:
            printf("[C CLIENT] Connection closed\n");
            break;

        default:
            break;
    }
    return 0;
}

static struct lws_protocols protocols[] = {
    { "example-protocol", websocket_cb, 0, 0 },
    { NULL, NULL, 0, 0 }
};

int main(void)
{
    struct lws_context_creation_info info;
    struct lws_context *context;
    struct lws_client_connect_info ccinfo;

    memset(&info, 0, sizeof(info));
    info.port = CONTEXT_PORT_NO_LISTEN;
    info.protocols = protocols;

    // ★ 关键：打开 TLS 全局初始化
    info.options |= LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;
    char ca_path[256];
    snprintf(ca_path, sizeof(ca_path), "%s/certs/my_ca.pem", getenv("HOME"));

    info.ssl_ca_filepath = ca_path;//单向认证CA证书路径，客户端认证服务器

    context = lws_create_context(&info);
    if (!context) {
        fprintf(stderr, "[C CLIENT] Failed to create context\n");
        return -1;
    }

    memset(&ccinfo, 0, sizeof(ccinfo));
    ccinfo.context = context;
    ccinfo.address = "127.0.0.1";
    ccinfo.port    = 8443;
    ccinfo.path    = "/";
    ccinfo.host    = "localhost";
    ccinfo.origin  = "localhost";
    ccinfo.protocol = protocols[0].name;

    ccinfo.ssl_connection =
        LCCSCF_USE_SSL;

    if (!lws_client_connect_via_info(&ccinfo)) {
        fprintf(stderr, "[C CLIENT] lws_client_connect_via_info failed\n");
        lws_context_destroy(context);
        return -1;
    }

    printf("[C CLIENT] Starting event loop...\n");
    while (lws_service(context, 1000) >= 0) { }

    lws_context_destroy(context);
    return 0;
}