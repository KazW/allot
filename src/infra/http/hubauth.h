#pragma once

#include <QString>
#include <optional>

class QHttpServerRequest;
class SqliteHub;

// Who a request to the hub comes from, if anyone it lets in. Keys are the
// first way in; a client certificate (Step B mTLS, slice 5) is another
// implementation of the same question, and what a principal may do is policy
// kept in the hub's database.
class HubAuthorizer {
  public:
    HubAuthorizer() = default;
    HubAuthorizer(const HubAuthorizer &) = delete;
    HubAuthorizer &operator=(const HubAuthorizer &) = delete;
    HubAuthorizer(HubAuthorizer &&) = delete;
    HubAuthorizer &operator=(HubAuthorizer &&) = delete;
    virtual ~HubAuthorizer() = default;
    // The principal the request is from; none when it isn't let in.
    [[nodiscard]] virtual std::optional<QString> principal(const QHttpServerRequest &request) const = 0;
};

// "Authorization: Bearer alk_…" with a key in use: the principal is the key's name.
class KeyAuthorizer : public HubAuthorizer {
  public:
    explicit KeyAuthorizer(const SqliteHub &keys) : m_keys(keys) {}
    [[nodiscard]] std::optional<QString> principal(const QHttpServerRequest &request) const override;

  private:
    const SqliteHub &m_keys;
};
