#include "infra/curl/hubclient.h"

#include "infra/plain/files.h"
#include "infra/plain/hubwire.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <curl/curl.h>
#include <memory>
#include <string>

namespace {
// The hub's answers are a line or two; more than this isn't one.
constexpr std::size_t MostAnswer = std::size_t{64} * 1024;

struct EasyFree {
    void operator()(CURL *handle) const { curl_easy_cleanup(handle); }
};
struct ListFree {
    void operator()(curl_slist *list) const { curl_slist_free_all(list); }
};
using Headers = std::unique_ptr<curl_slist, ListFree>;

void add(Headers &headers, const std::string &line) {
    // Appends in place; only the first line makes a new head.
    curl_slist *head = curl_slist_append(headers.get(), line.c_str());
    if (!headers)
        headers.reset(head);
}

// libcurl's write callback: anything but the size it was given stops the transfer.
std::size_t keep(const char *data, std::size_t one, std::size_t size, void *into) {
    auto &answer = *static_cast<std::string *>(into);
    if (answer.size() + (one * size) > MostAnswer)
        return 0;
    answer.append(data, one * size);
    return one * size;
}

// The key in a token file, without the newline an editor leaves.
std::string tokenIn(const std::string &file) {
    const std::string text = Plain::readFile(file);
    return text.substr(0, text.find_first_of(" \t\r\n"));
}

// Whom to trust, and who this is.
void setCertificates(CURL *curl, const HubAccess &access) {
    if (!access.caFile.empty()) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, access.caFile.c_str());
        // Without this, a libcurl built with a folder of authorities trusts those too.
        curl_easy_setopt(curl, CURLOPT_CAPATH, static_cast<const char *>(nullptr));
    }
    if (!access.certFile.empty())
        curl_easy_setopt(curl, CURLOPT_SSLCERT, access.certFile.c_str());
    if (!access.keyFile.empty())
        curl_easy_setopt(curl, CURLOPT_SSLKEY, access.keyFile.c_str());
}
}  // namespace

Outcome CurlHubClient::send(const IngestBatch &batch) {
    const auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(m_deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0)
        return Outcome::failure("Out of time; the rest goes with the next push");
    const std::unique_ptr<CURL, EasyFree> handle(curl_easy_init());
    if (!handle)
        return Outcome::failure("Couldn't start libcurl");
    Headers headers;
    add(headers, "Content-Type: application/json");
    if (!m_access.tokenFile.empty()) {
        const std::string token = tokenIn(m_access.tokenFile);
        if (token.empty())
            return Outcome::failure("Can't read a key from " + m_access.tokenFile);
        add(headers, "Authorization: Bearer " + token);
    }
    const std::string url = m_access.url + "/v1/ingest";
    const std::string body = Plain::pushText(batch);
    std::string answer;
    std::array<char, CURL_ERROR_SIZE> problem{};
    CURL *curl = handle.get();
    const auto set = [curl](CURLoption option, auto value) { curl_easy_setopt(curl, option, value); };
    set(CURLOPT_URL, url.c_str());
    set(CURLOPT_PROTOCOLS_STR, "http,https");
    set(CURLOPT_HTTPHEADER, headers.get());
    set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
    set(CURLOPT_POSTFIELDS, body.c_str());
    set(CURLOPT_TIMEOUT_MS, static_cast<long>(left.count()));
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_QUICK_EXIT, 1L);  // a name lookup that hangs doesn't outlast the time limit
    set(CURLOPT_ERRORBUFFER, problem.data());
    set(CURLOPT_WRITEFUNCTION, &keep);
    set(CURLOPT_WRITEDATA, static_cast<void *>(&answer));
    setCertificates(curl, m_access);

    const CURLcode result = curl_easy_perform(curl);
    if (result != CURLE_OK)
        return Outcome::failure("Can't reach the hub at " + m_access.url + ": "
                                + (problem.front() != '\0' ? problem.data() : curl_easy_strerror(result)));
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    return Plain::pushOutcome(status, answer);
}
