#include "EchoServer.h"
int main(int argc, char *argv[])
{
    signal(SIGPIPE, SIG_IGN);
    if (argc != 3)
    {
        printf("usage: ./tcpepoll ip port\n");
        printf("example: ./tcpepoll 192.168.150.128 5085\n\n");
        return -1;
    }
    EchoServer echoserver(argv[1],atoi(argv[2]),3,3); 
    echoserver.Start();
    return 0;
}