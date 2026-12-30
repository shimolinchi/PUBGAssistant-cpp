#include "RecognitionThread.hpp"
#include "ScopeExit.hpp"
#include <condition_variable>
#include <future>
#include <stdexcept>

using namespace std::chrono_literals;
namespace {
void require(bool value,const char* message) {if(!value) throw std::runtime_error(message);}
template<class Predicate> bool wait(Predicate&& predicate) {
    const auto deadline=std::chrono::steady_clock::now()+2s;
    while(!predicate() && std::chrono::steady_clock::now()<deadline) std::this_thread::sleep_for(1ms);
    return predicate();
}
void testStopFencesWorker() {
    std::mutex mutex;std::condition_variable condition;bool entered=false,release=false;
    pubg::RecognitionThread worker("test-fence");
    require(worker.setEnabled(true,[&] {
        std::unique_lock lock(mutex);entered=true;condition.notify_all();
        condition.wait(lock,[&]{return release;});
    },[] {}),"could not start worker");
    {std::unique_lock lock(mutex);require(condition.wait_for(lock,2s,[&]{return entered;}),"worker never entered");}
    auto stopped=std::async(std::launch::async,[&]{worker.stop();});
    const bool fenced=stopped.wait_for(20ms)==std::future_status::timeout;
    {std::lock_guard lock(mutex);release=true;}condition.notify_all();stopped.get();
    require(fenced && !worker.enabled(),"stop returned before old callback completed");
}
void testCallbackStopAndHostRestart() {
    pubg::RecognitionThread worker("test-self-stop");std::atomic_int runs{0};
    auto run=[&] {++runs;worker.setEnabled(false,[] {},[] {});};
    require(worker.setEnabled(true,run,[] {}) && wait([&]{return runs==1 && !worker.enabled();}),"callback stop failed");
    require(worker.setEnabled(true,run,[] {}) && wait([&]{return runs==2 && !worker.enabled();}),"host could not restart completed thread");
    worker.stop();
}
void testConcurrentControlAndRecovery() {
    pubg::RecognitionThread worker("test-concurrent");
    std::atomic_int active{0},peak{0};
    auto run=[&] {
        const int count=++active;int previous=peak;
        while(count>previous && !peak.compare_exchange_weak(previous,count)) {}
        const pubg::ScopeExit finish([&]() noexcept {--active;});
        while(!worker.stopRequested()) std::this_thread::sleep_for(1ms);
    };
    std::thread one([&]{for(int i=0;i<20;++i) worker.setEnabled(true,run,[] {});});
    std::thread two([&]{for(int i=0;i<20;++i) {worker.stop();worker.setEnabled(true,run,[] {});}});
    one.join();two.join();worker.stop();
    require(peak<=1 && active==0 && !worker.enabled(),"concurrent lifecycle overlapped old/new workers");
    std::atomic_int attempts{0},successes{0};
    require(worker.setEnabled(true,[&] {
        while(!worker.stopRequested()) {
            worker.guardedStep([&] {
                if(++attempts==1) throw std::runtime_error("injected capture error");
                ++successes;worker.setEnabled(false,[] {},[] {});
            },[] {throw std::runtime_error("injected callback error");});
        }
    },[] {}),"recovery worker failed to start");
    require(wait([&]{return successes==1 && !worker.enabled();}),"guarded frame failure killed recovery");
    worker.stop();const auto health=worker.health();
    require(health.failures==2 && health.last_failure=="injected callback error","failure diagnostics lost errors");
}
void testInterruptibleWaitFor() {
    pubg::RecognitionThread worker("test-waitfor");
    std::atomic_bool sleeping{false};
    require(worker.setEnabled(true,[&] {
        sleeping.store(true, std::memory_order_release);
        (void)worker.waitFor(5s);
    },[] {}),"waitFor worker failed to start");
    require(wait([&]{return sleeping.load(std::memory_order_acquire);}),"worker did not enter waitFor");
    const auto t0=std::chrono::steady_clock::now();
    worker.stop();
    const auto elapsed=std::chrono::steady_clock::now()-t0;
    require(elapsed<250ms && !worker.enabled(),"waitFor was not interrupted promptly by stop()");
}
}
int main() {
    try {testStopFencesWorker();testCallbackStopAndHostRestart();testConcurrentControlAndRecovery();testInterruptibleWaitFor();
        std::cout<<"Recognition lifecycle fences, callback stop, restart, concurrency and exception recovery passed\n";return 0;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
}
