#include "RtmpServer.h"
#include <cstdio>
#include <cstdlib>

int main(int argc, char* argv[])
{
    if (argc != 3) {
        printf("usage: ./rtmp_server ip port\n");
        printf("example: ./rtmp_server 0.0.0.0 1935\n\n");
        return -1;
    }

    RtmpServer server(argv[1], atoi(argv[2]), 3);
    server.start();
    return 0;
}
