#include "http.hpp"

#include "beatsaber-hook/shared/utils/typedefs-wrappers.hpp"
#include "bsml/shared/BSML/MainThreadScheduler.hpp"
#include "custom-types/shared/delegate.hpp"
#include "System/Action_1.hpp"
#include "UnityEngine/AsyncOperation.hpp"
#include "UnityEngine/Networking/DownloadHandler.hpp"
#include "UnityEngine/Networking/UnityWebRequest.hpp"
#include "UnityEngine/Networking/UnityWebRequestAsyncOperation.hpp"

using UnityEngine::Networking::UnityWebRequest;

namespace syn::http {

void RunOnMain(std::function<void()> fn) { BSML::MainThreadScheduler::Schedule(std::move(fn)); }
void RunOnMainAfter(float s, std::function<void()> fn) { BSML::MainThreadScheduler::ScheduleAfterTime(s, std::move(fn)); }

namespace {
struct State {
    SafePtr<UnityWebRequest> req;
    SafePtr<UnityEngine::Networking::UnityWebRequestAsyncOperation> op;
    bool finished = false, aborted = false;
};

struct JobImpl : Job {
    std::shared_ptr<State> st;
    void Abort() override {
        st->aborted = true;
        if (!st->finished && st->req) { try { st->req->Abort(); } catch (...) {} }
    }
};

void Poll(std::shared_ptr<State> st, std::function<void(float)> progress,
          std::function<void(bool, std::string, std::vector<uint8_t>)> done) {
    if (st->finished) return;
    if (st->aborted) { st->finished = true; return; }  // caller discarded the job: no callback
    UnityWebRequest* r = st->req.ptr();
    if (!r->get_isDone()) {
        if (progress) progress((st->op ? st->op->get_progress() : 0.f));
        RunOnMainAfter(0.1f, [=] { Poll(st, progress, done); });
        return;
    }
    st->finished = true;
    long code = (long)r->get_responseCode();
    std::string err = std::string(r->get_error());
    if (code != 200) { done(false, err.empty() ? "HTTP " + std::to_string(code) : err, {}); return; }
    auto data = r->get_downloadHandler()->get_data();
    std::vector<uint8_t> bytes(data.begin(), data.end());
    if (progress) progress(1.f);
    done(true, "", std::move(bytes));
}
}  // namespace

std::shared_ptr<Job> GetBytes(const std::string& url, std::function<void(float)> progress,
                              std::function<void(bool, std::string, std::vector<uint8_t>)> done) {
    auto job = std::make_shared<JobImpl>();
    job->st = std::make_shared<State>();
    auto st = job->st;
    RunOnMain([=] {
        if (st->aborted) return;
        try {
            st->req.emplace(UnityWebRequest::Get(StringW(url)));
            st->op.emplace(st->req->SendWebRequest());
        } catch (...) { st->finished = true; done(false, "failed to create request", {}); return; }
        Poll(st, progress, done);
    });
    return job;
}

void GetString(const std::string& url, std::function<void(bool, int, std::string)> done) {
    GetBytes(url, nullptr, [done](bool ok, std::string err, std::vector<uint8_t> data) {
        int code = ok ? 200 : 0;
        (void)err;
        done(ok, code, std::string(data.begin(), data.end()));
    });
}

}  // namespace syn::http
