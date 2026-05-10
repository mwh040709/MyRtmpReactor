#include <thread>
#include <stdio.h>
#include <stdlib.h>
#include <atomic>
#include <condition_variable>
#include <vector>
#include <queue>
#include <unistd.h>
#include <functional>
#include <mutex>
#include <string>
class Pool{
private:
    std::vector<std::thread> threadpools_;
    std::queue<std::function<void()>> taskqueue_;
    std::mutex mutex_;
    std::condition_variable condition_;
    std::atomic_bool stop_;
    std::string threadtype_;
public:
    Pool(size_t threadnum,std::string threadtype):threadtype_(threadtype){
        for(int i=0;i<threadnum;i++){
            threadpools_.emplace_back([this](){
                while(stop_==false){
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(mutex_);
                        condition_.wait(lock,[this](){
                            return ((stop_==true)||(!taskqueue_.empty()));
                        });
                        if((stop_==true)&&(taskqueue_.empty()))return;
                        task=std::move(taskqueue_.front());
                        taskqueue_.pop();
                    }
                    task();
                }
            });
        }
    }
    ~Pool(){
        stop_=true;
        condition_.notify_all();
        for(auto &it:threadpools_){
            it.join();
        }
    }
    void addtask(std::function<void()> task){
        {
            std::lock_guard<std::mutex> lock(mutex_);
            taskqueue_.push(task);
        }
        condition_.notify_one();
    }
};