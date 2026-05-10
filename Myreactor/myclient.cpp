#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <time.h>

int main(int argc, char *argv[])
{
    if (argc != 3)
    {
        printf("usage:./client ip port\n");
        printf("example:./client 192.168.150.128 5085\n\n");
        return -1;
    }
    int sockfd;
    struct sockaddr_in servaddr;
    char buf[1024];
    if ((sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0)
    {
        perror("socker error");
        return -1;
    }
    memset(&servaddr, 0, sizeof(servaddr));
    servaddr.sin_family = AF_INET;
    servaddr.sin_port = htons(atoi(argv[2]));
    servaddr.sin_addr.s_addr = inet_addr(argv[1]);
    if (connect(sockfd, (struct sockaddr *)&servaddr, sizeof(servaddr)) != 0)
    {
        printf("connect(%s:%s) failed.\n", argv[1], argv[2]);
        close(sockfd);
        return -1;
    }
    printf("connect ok.\n");
    for (int i = 0; i < 1; i++)
    {
        memset(buf, 0, sizeof(buf));
        //printf("please input:");
        //scanf("%s", buf);
        sprintf(buf,"这是第%d个超级女生",i);
        char tembuf[1024];
        memset(tembuf,0,sizeof(tembuf));
        int len=strlen(buf);
        memcpy(tembuf,&len,4);
        memcpy(tembuf+4,buf,len);
        send(sockfd, tembuf, len+4, 0);
        //printf("%s\n",tembuf);
    }
    for (int i = 0; i < 1; i++){
        int len;
        recv(sockfd,&len,4,0);
        memset(buf, 0, sizeof(buf));
        recv(sockfd,buf,len,0);
        printf("recv:%s\n", buf);
    }
}