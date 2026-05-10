#include "Epoll.h"
Epoll::Epoll(){
   if((epollfd_=epoll_create(1))==-1){
    printf("epoll_create() failed(%d).\n",errno);exit(-1);
   }
}

Epoll::~Epoll(){
    close(epollfd_);
}

int Epoll::fd(){
    return epollfd_;
}

void Epoll::addfd(int fd,uint32_t op){
    epoll_event ev;
    ev.data.fd=fd;
    ev.events=op;
    epoll_ctl(epollfd_,EPOLL_CTL_ADD,fd,&ev);
}

std::vector<Channel *> Epoll::loop(int timeout){
    std::vector<Channel *> emp;
    bzero(events_,sizeof(events_));
    int infds=epoll_wait(epollfd_,events_,Maxn,timeout);
    // 返回失败。
    if (infds < 0)
    {
        perror("epoll_wait() failed"); exit(-1);
    }

    // 超时。
    if (infds == 0)
    {
        return emp;
    }

    // 如果infds>0，表示有事件发生的fd的数量。
    for (int ii=0;ii<infds;ii++)       // 遍历epoll返回的数组events_。
    {
        Channel *ch=(Channel *)events_[ii].data.ptr;
        ch->setrevents(events_[ii].events);
        emp.push_back(ch);
    }
    return emp;
}

void Epoll::updatechannel(Channel *ch){
    epoll_event ev;
    ev.data.ptr=ch;
    ev.events=ch->events();

    if(ch->inepoll()){
        epoll_ctl(epollfd_,EPOLL_CTL_MOD,ch->fd(),&ev);
    }else{
        epoll_ctl(epollfd_,EPOLL_CTL_ADD,ch->fd(),&ev);
        ch->setinepoll();
    }
}

void Epoll::removechannel(Channel *ch){
    if(ch->inepoll()){
        epoll_ctl(epollfd_,EPOLL_CTL_DEL,ch->fd(),0);
    }
}