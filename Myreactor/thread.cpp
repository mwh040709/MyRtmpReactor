#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <thread>
#include <atomic>
#include <iostream>
#include <queue>
#include <mutex>
#include <condition_variable>
std::atomic_bool stop(false);
std::queue<int> q;
std::condition_variable cv;
std::mutex mutex_;
void producer(){
    for(int i=1;i<=10;i++){
        {
            std::lock_guard<std::mutex> lock(mutex_);
            std::cout<<"produce "<<i<<std::endl;
            q.push(i);
        }
        cv.notify_one();
        // std::this_thread::sleep_for(std::chrono::milliseconds(100));
        sleep(1);
    }
    stop=true;
    cv.notify_all();
}
void consumer(){
    while(true){
        std::unique_lock<std::mutex> lock(mutex_);
        cv.wait(lock,[](){
            return !q.empty()||stop==true;
        });
        if(stop==true&&q.empty())return;
        int t=q.front();
        std::cout<<"consume:"<<t<<std::endl;
        q.pop();
    }
}
int main(){
    std::thread t1(producer);
    std::thread t2(consumer);
    std::thread t3(consumer);
    t1.join();
    t2.join();
    t3.join();
    return 0;
}