#pragma once
// HTTP(S) through UnityWebRequest (native libcurl cannot see the system CA store on Quest).
// All callbacks run on the Unity main thread.
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace syn::http {

void GetString(const std::string& url, std::function<void(bool ok, int code, std::string body)> done);

struct Job {
    virtual ~Job() = default;
    virtual void Abort() = 0;
};
// Downloads raw bytes. `progress` is 0..1 and called roughly every 100 ms.
std::shared_ptr<Job> GetBytes(const std::string& url, std::function<void(float)> progress,
                              std::function<void(bool ok, std::string error, std::vector<uint8_t> data)> done);

// Schedules `fn` on the Unity main thread (safe from any thread).
void RunOnMain(std::function<void()> fn);
void RunOnMainAfter(float seconds, std::function<void()> fn);

}  // namespace syn::http
