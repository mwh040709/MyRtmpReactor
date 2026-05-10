#include "Eventloop.h"

Eventloop::Eventloop() : ep_(new Epoll),wakeupfd_(eventfd(0,EFD_NONBLOCK)),wakechannel_(new Channel(this,wakeupfd_))
{
    wakechannel_->setreadcallback(std::bind(&Eventloop::handlewakeup,this));
    wakechannel_->enablereading();
}

Eventloop::~Eventloop()
{
     //delete ep_;
}

void Eventloop::run()
{
    threadid_=syscall(SYS_gettid);
    while (true)
    {
        std::vector<Channel *> channels = ep_->loop();
        if (channels.size() == 0)
        {
            epolltimeoutcallback_(this);
        }
        else
        {
            for (auto &ch : channels)
            {
                ch->handleevent();
            }
        }
    }
}

Epoll* Eventloop::ep()
{
    return ep_.get();
}

void Eventloop::setepolltimeoutcallback(std::function<void(Eventloop *)> fn)
{
    epolltimeoutcallback_ = fn;
}

void Eventloop::removechannel(Channel *conn){
    ep_->removechannel(conn);
}


bool Eventloop::isinloopthread(){
    return  threadid_==syscall(SYS_gettid);
}


void Eventloop::queueinloop(std::function<void()> fn){
    {
        std::lock_guard<std::mutex> gd(this->mutex_);
        taskqueue_.push(fn);
    }
    //唤醒事件循环
    wakeup();
}


void Eventloop::wakeup(){
    uint64_t val=1;
    write(wakeupfd_,&val,sizeof(val));
}


void Eventloop::handlewakeup(){
    printf("handlewakeup() threadid is %ld\n",syscall(SYS_gettid));
    uint64_t val;
    read(wakeupfd_,&val,sizeof val);
    std::function<void()> task;
    std::lock_guard<std::mutex> gd(mutex_); 
    while(taskqueue_.size()>0){
        task=std::move(taskqueue_.front());
        taskqueue_.pop();
        task();
    }
}