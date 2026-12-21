#include "infra/curl/transfer.h"

#include "infra/plain/files.h"
#include "infra/plain/text.h"

#include <array>
#include <cstddef>
#include <curl/curl.h>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace {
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

// Where libcurl's write callback puts the answer, and how much it may be.
struct Sink {
    std::string answer;
    std::size_t most = 0;
};

// libcurl's write callback: anything but the size it was given stops the transfer.
std::size_t keep(const char *data, std::size_t one, std::size_t size, void *into) {
    auto &sink = *static_cast<Sink *>(into);
    if (sink.answer.size() + (one * size) > sink.most)
        return 0;
    sink.answer.append(data, one * size);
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

// The headers of a request: its type and, with a token file, the key in it.
// Empty, with the reason in `error`, when the key can't be read.
Headers headersFor(const HubAccess &access, const HubRequest &request, std::string &error) {
    Headers headers;
    if (request.body)
        add(headers, "Content-Type: application/json");
    else
        add(headers, "Accept: application/json");
    if (!access.tokenFile.empty()) {
        const std::string token = tokenIn(access.tokenFile);
        if (token.empty()) {
            error = "Can't read a key from " + access.tokenFile;
            return {};
        }
        add(headers, "Authorization: Bearer " + token);
    }
    return headers;
}
}  // namespace

HubAnswer hubRequest(const HubAccess &access, const HubRequest &request) {
    HubAnswer result;
    const std::unique_ptr<CURL, EasyFree> handle(curl_easy_init());
    if (!handle) {
        result.error = "Couldn't start libcurl";
        return result;
    }
    const Headers headers = headersFor(access, request, result.error);
    if (!headers)
        return result;
    const std::string url = access.url + request.path;
    Sink sink{{}, request.most};
    std::array<char, CURL_ERROR_SIZE> problem{};
    CURL *curl = handle.get();
    const auto set = [curl](CURLoption option, auto value) { curl_easy_setopt(curl, option, value); };
    set(CURLOPT_URL, url.c_str());
    set(CURLOPT_PROTOCOLS_STR, "http,https");
    // Plain http is only for a hub on this machine (hubAccessProblem). A proxy from the
    // environment would be another one, and would get the key in the clear.
    if (Plain::lower(access.url.substr(0, 7)) == "http://")
        set(CURLOPT_NOPROXY, "*");
    set(CURLOPT_HTTPHEADER, headers.get());
    if (request.body) {
        set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body->size()));
        set(CURLOPT_POSTFIELDS, request.body->c_str());
    }
    set(CURLOPT_TIMEOUT_MS, static_cast<long>(request.timeout.count()));
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_QUICK_EXIT, 1L);  // a name lookup that hangs doesn't outlast the time limit
    set(CURLOPT_ERRORBUFFER, problem.data());
    set(CURLOPT_WRITEFUNCTION, &keep);
    set(CURLOPT_WRITEDATA, static_cast<void *>(&sink));
    setCertificates(curl, access);

    const CURLcode code = curl_easy_perform(curl);
    if (code != CURLE_OK) {
        result.timedOut = code == CURLE_OPERATION_TIMEDOUT;
        result.error = "Can't reach the hub at " + access.url + ": "
                       + (problem.front() != '\0' ? problem.data() : curl_easy_strerror(code));
        return result;
    }
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &result.status);
    result.body = std::move(sink.answer);
    return result;
}

std::string percentEncoded(const std::string &text) {
    constexpr std::string_view Digits = "0123456789ABCDEF";
    std::string encoded;
    for (const char c : text) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'
                           || c == '.' || c == '_' || c == '~';
        if (plain) {
            encoded += c;
            continue;
        }
        const auto byte = static_cast<unsigned char>(c);
        encoded += '%';
        encoded += Digits[byte >> 4U];
        encoded += Digits[byte & 0x0FU];
    }
    return encoded;
}
