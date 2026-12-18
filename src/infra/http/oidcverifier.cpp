#include "infra/http/oidcverifier.h"

#include "domain/clock.h"

#include <QEventLoop>
#include <QFile>
#include <QHttpHeaders>
#include <QHttpServerRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QTextStream>
#include <algorithm>
#include <memory>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <utility>
#include <vector>

struct OidcKey {
    std::optional<QString> kid;
    QString kty;  // "RSA" or "EC"
    std::optional<QString> alg;
    std::optional<QString> use;
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{nullptr, &EVP_PKEY_free};
};

namespace {
using Bignum = std::unique_ptr<BIGNUM, decltype(&BN_free)>;
using ParamBuilder = std::unique_ptr<OSSL_PARAM_BLD, decltype(&OSSL_PARAM_BLD_free)>;
using Params = std::unique_ptr<OSSL_PARAM, decltype(&OSSL_PARAM_free)>;
using PkeyContext = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
using Pkey = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;

// The smallest RSA key taken, in bits.
constexpr int MinRsaBits = 2048;
constexpr qint64 MaxDocument = OidcVerifier::MaxDocument;

// base64url without padding, as JOSE writes it; none when it isn't.
std::optional<QByteArray> base64url(const QByteArray &text) {
    const bool alphabet = std::all_of(text.cbegin(), text.cend(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
    if (text.isEmpty() || !alphabet || text.size() % 4 == 1)
        return std::nullopt;
    auto decoded = QByteArray::fromBase64Encoding(text, QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals
                                                            | QByteArray::AbortOnBase64DecodingErrors);
    return decoded ? std::optional<QByteArray>(*decoded) : std::nullopt;
}

std::optional<QByteArray> member64(const QJsonObject &jwk, const char *name) {
    const QJsonValue value = jwk.value(QLatin1String(name));
    return value.isString() ? base64url(value.toString().toLatin1()) : std::nullopt;
}

std::optional<QString> optionalString(const QJsonObject &o, const char *name) {
    const QJsonValue value = o.value(QLatin1String(name));
    return value.isString() ? std::optional<QString>(value.toString()) : std::nullopt;
}

using Bytes = std::vector<unsigned char>;

// Bytes as OpenSSL takes them.
Bytes bytesOf(const QByteArray &bytes) { return {bytes.cbegin(), bytes.cend()}; }

BIGNUM *bignumOf(const QByteArray &bytes) {
    const Bytes data = bytesOf(bytes);
    return BN_bin2bn(data.data(), static_cast<int>(data.size()), nullptr);
}

Bignum bignum(const QByteArray &bytes) { return {bignumOf(bytes), &BN_free}; }

// A public key from its parameters.
Pkey fromParams(const char *type, OSSL_PARAM_BLD *builder) {
    const Params params(OSSL_PARAM_BLD_to_param(builder), &OSSL_PARAM_free);
    const PkeyContext context(EVP_PKEY_CTX_new_from_name(nullptr, type, nullptr), &EVP_PKEY_CTX_free);
    EVP_PKEY *made = nullptr;
    if (!params || !context || EVP_PKEY_fromdata_init(context.get()) != 1
        || EVP_PKEY_fromdata(context.get(), &made, EVP_PKEY_PUBLIC_KEY, params.get()) != 1)
        return {nullptr, &EVP_PKEY_free};
    return {made, &EVP_PKEY_free};
}

Pkey rsaKey(const QJsonObject &jwk) {
    const std::optional<QByteArray> n = member64(jwk, "n");
    const std::optional<QByteArray> e = member64(jwk, "e");
    const ParamBuilder builder(OSSL_PARAM_BLD_new(), &OSSL_PARAM_BLD_free);
    if (!n || !e || !builder)
        return {nullptr, &EVP_PKEY_free};
    const Bignum modulus = bignum(*n);
    const Bignum exponent = bignum(*e);
    if (!modulus || !exponent || OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_N, modulus.get()) != 1
        || OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_E, exponent.get()) != 1)
        return {nullptr, &EVP_PKEY_free};
    Pkey key = fromParams("RSA", builder.get());
    if (key && EVP_PKEY_get_bits(key.get()) < MinRsaBits)
        key.reset();
    return key;
}

Pkey ecKey(const QJsonObject &jwk) {
    const std::optional<QByteArray> x = member64(jwk, "x");
    const std::optional<QByteArray> y = member64(jwk, "y");
    const ParamBuilder builder(OSSL_PARAM_BLD_new(), &OSSL_PARAM_BLD_free);
    if (jwk.value("crv").toString() != "P-256" || !x || !y || x->size() != 32 || y->size() != 32 || !builder)
        return {nullptr, &EVP_PKEY_free};
    const QByteArray point = QByteArray(1, '\x04') + *x + *y;
    if (OSSL_PARAM_BLD_push_utf8_string(builder.get(), OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0) != 1
        || OSSL_PARAM_BLD_push_octet_string(builder.get(), OSSL_PKEY_PARAM_PUB_KEY, point.constData(),
                                            static_cast<size_t>(point.size()))
               != 1)
        return {nullptr, &EVP_PKEY_free};
    Pkey key = fromParams("EC", builder.get());
    // The point is on the curve.
    const PkeyContext check(key ? EVP_PKEY_CTX_new_from_pkey(nullptr, key.get(), nullptr) : nullptr,
                            &EVP_PKEY_CTX_free);
    if (!check || EVP_PKEY_public_check(check.get()) != 1)
        key.reset();
    return key;
}

// One key of a JWKS; none when it isn't one allot can verify with.
std::unique_ptr<OidcKey> keyOf(const QJsonObject &jwk) {
    auto key = std::make_unique<OidcKey>();
    key->kty = jwk.value("kty").toString();
    key->kid = optionalString(jwk, "kid");
    key->alg = optionalString(jwk, "alg");
    key->use = optionalString(jwk, "use");
    if (key->kty == "RSA")
        key->key = rsaKey(jwk);
    else if (key->kty == "EC")
        key->key = ecKey(jwk);
    return key->key ? std::move(key) : nullptr;
}

// A JWS signature of ES256 (r || s, 32 bytes each) as the DER OpenSSL verifies.
std::optional<Bytes> derSignature(const QByteArray &raw) {
    if (raw.size() != 64)
        return std::nullopt;
    const std::unique_ptr<ECDSA_SIG, decltype(&ECDSA_SIG_free)> sig(ECDSA_SIG_new(), &ECDSA_SIG_free);
    BIGNUM *r = bignumOf(raw.left(32));
    BIGNUM *s = bignumOf(raw.mid(32));
    // On success the signature owns them.
    if (!sig || r == nullptr || s == nullptr || ECDSA_SIG_set0(sig.get(), r, s) != 1) {
        BN_free(r);
        BN_free(s);
        return std::nullopt;
    }
    const int size = i2d_ECDSA_SIG(sig.get(), nullptr);
    if (size <= 0)
        return std::nullopt;
    Bytes der(static_cast<std::size_t>(size));
    unsigned char *out = der.data();
    return i2d_ECDSA_SIG(sig.get(), &out) == size ? std::optional<Bytes>(der) : std::nullopt;
}

bool signatureFits(const OidcKey &key, const QString &alg, const QByteArray &input, const QByteArray &signature) {
    const std::optional<Bytes> sig = alg == "ES256" ? derSignature(signature) : bytesOf(signature);
    const Bytes data = bytesOf(input);
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    return sig && context && EVP_DigestVerifyInit(context.get(), nullptr, EVP_sha256(), nullptr, key.key.get()) == 1
           && EVP_DigestVerify(context.get(), sig->data(), sig->size(), data.data(), data.size()) == 1;
}

// A token taken apart; not yet verified.
struct Token {
    QJsonObject header;
    QJsonObject claims;
    QByteArray signingInput;  // header.payload, as signed
    QByteArray signature;
};

std::optional<QJsonObject> jsonObject(const QByteArray &part) {
    const std::optional<QByteArray> bytes = base64url(part);
    if (!bytes)
        return std::nullopt;
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(*bytes, &parse);
    return parse.error == QJsonParseError::NoError && doc.isObject() ? std::optional<QJsonObject>(doc.object())
                                                                     : std::nullopt;
}

std::optional<Token> tokenOf(const QByteArray &text, QString *error) {
    if (text.size() > OidcVerifier::MaxToken) {
        *error = QStringLiteral("The token isn't a JWT");
        return std::nullopt;
    }
    const QList<QByteArray> parts = text.split('.');
    if (parts.size() != 3) {
        *error = QStringLiteral("The token isn't a JWT");
        return std::nullopt;
    }
    const std::optional<QJsonObject> header = jsonObject(parts.at(0));
    const std::optional<QJsonObject> claims = jsonObject(parts.at(1));
    const std::optional<QByteArray> signature = base64url(parts.at(2));
    if (!header || !claims || !signature) {
        *error = QStringLiteral("The token isn't a JWT");
        return std::nullopt;
    }
    return Token{*header, *claims, parts.at(0) + '.' + parts.at(1), *signature};
}

bool audienceFits(const QJsonValue &aud, const QStringList &audiences) {
    if (aud.isString())
        return audiences.contains(aud.toString());
    const QJsonArray list = aud.toArray();
    const bool strings = std::all_of(list.begin(), list.end(), [](const QJsonValue &v) { return v.isString(); });
    return aud.isArray() && strings && std::any_of(list.begin(), list.end(), [&audiences](const QJsonValue &v) {
               return audiences.contains(v.toString());
           });
}

// Why the claims don't let the token in; empty when they do.
QString claimsProblem(const QJsonObject &claims, const OidcConfig &config, std::int64_t nowMs) {
    const double now = static_cast<double>(nowMs) / 1000.0;
    const auto leeway = static_cast<double>(OidcVerifier::Leeway);
    const QJsonValue iss = claims.value("iss");
    if (!iss.isString() || iss.toString() != config.issuer)
        return QStringLiteral("The token isn't from %1").arg(config.issuer);
    if (!audienceFits(claims.value("aud"), config.audiences))
        return QStringLiteral("The token isn't for this hub");
    const QJsonValue exp = claims.value("exp");
    if (!exp.isDouble())
        return QStringLiteral("The token has no expiry");
    if (now > exp.toDouble() + leeway)
        return QStringLiteral("The token has expired");
    const QJsonValue nbf = claims.value("nbf");
    if (!nbf.isUndefined() && (!nbf.isDouble() || now + leeway < nbf.toDouble()))
        return QStringLiteral("The token isn't valid yet");
    return {};
}

// The issuer's discovery document's URL.
QUrl discoveryUrl(QString issuer) {
    while (issuer.endsWith('/'))
        issuer.chop(1);
    return {issuer + "/.well-known/openid-configuration"};
}

// A JSON object read from a body; none when it isn't one.
std::optional<QJsonObject> objectOf(const QByteArray &body) {
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parse);
    return parse.error == QJsonParseError::NoError && doc.isObject() ? std::optional<QJsonObject>(doc.object())
                                                                     : std::nullopt;
}
}  // namespace

bool oidcFetchable(const QUrl &url) { return url.isValid() && url.scheme() == "https" && !url.host().isEmpty(); }

NetworkFetcher::NetworkFetcher(const QList<QSslCertificate> &extraAuthorities, int timeoutMs)
    : m_tls(QSslConfiguration::defaultConfiguration()), m_timeoutMs(timeoutMs) {
    m_tls.addCaCertificates(extraAuthorities);
}

std::optional<QByteArray> NetworkFetcher::get(const QUrl &url, QString *error) {
    QNetworkAccessManager manager;
    QNetworkRequest request(url);
    request.setSslConfiguration(m_tls);
    request.setTransferTimeout(m_timeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(3);
    const std::unique_ptr<QNetworkReply> reply(manager.get(request));
    QObject::connect(reply.get(), &QNetworkReply::downloadProgress, reply.get(), [&reply](qint64 received, qint64) {
        if (received > MaxDocument)
            reply->abort();
    });
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, reply.get(), &QNetworkReply::abort);
    deadline.start(m_timeoutMs);
    QEventLoop loop;
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (!reply->isFinished())
        loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError || status < 200 || status > 299) {
        *error = QStringLiteral("%1: %2").arg(url.toString(), reply->errorString());
        return std::nullopt;
    }
    QByteArray body = reply->read(MaxDocument + 1);
    if (body.size() > MaxDocument) {
        *error = QStringLiteral("%1: more than %2 bytes").arg(url.toString()).arg(MaxDocument);
        return std::nullopt;
    }
    return body;
}

bool loadAuthorities(const QString &path, QList<QSslCertificate> *certificates, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Can't read %1").arg(path);
        return false;
    }
    *certificates = QSslCertificate::fromData(file.readAll(), QSsl::Pem);
    if (certificates->isEmpty()) {
        *error = QStringLiteral("%1 has no PEM certificates").arg(path);
        return false;
    }
    return true;
}

OidcVerifier::OidcVerifier(OidcConfig config, OidcFetcher &fetcher, const Clock &clock)
    : m_config(std::move(config)), m_fetcher(fetcher), m_clock(clock), m_jwksUrl(m_config.jwksUrl) {}

OidcVerifier::~OidcVerifier() = default;

std::vector<const OidcKey *> OidcVerifier::keysFor(const QString &alg, const std::optional<QString> &kid) const {
    const QString kty = alg == "RS256" ? QStringLiteral("RSA") : QStringLiteral("EC");
    std::vector<const OidcKey *> found;
    found.reserve(m_keys.size());
    for (const std::unique_ptr<OidcKey> &key : m_keys) {
        const bool usable = key->kty == kty && (!key->use || *key->use == "sig") && (!key->alg || *key->alg == alg);
        if (usable && (!kid || key->kid == kid))
            found.push_back(key.get());
    }
    return found;
}

OidcVerifier::Result OidcVerifier::verify(const QByteArray &text) {
    QString problem;
    const std::optional<Token> token = tokenOf(text, &problem);
    if (!token)
        return {false, {}, problem};
    const QJsonValue alg = token->header.value("alg");
    if (alg != QJsonValue("RS256") && alg != QJsonValue("ES256"))
        return {false, {}, QStringLiteral("The token isn't signed with RS256 or ES256")};
    // RFC 7515 4.1.11: no extension is understood here, so none may be critical.
    if (token->header.contains("crit"))
        return {false, {}, QStringLiteral("The token has critical header extensions")};
    const QJsonValue kidValue = token->header.value("kid");
    if (!kidValue.isUndefined() && !kidValue.isString())
        return {false, {}, QStringLiteral("The token isn't a JWT")};
    const std::optional<QString> kid = kidValue.isString() ? std::optional<QString>(kidValue.toString()) : std::nullopt;
    std::vector<const OidcKey *> keys = keysFor(alg.toString(), kid);
    // A key the hub hasn't fetched yet: the issuer may have rotated them.
    if (keys.empty() && refreshIfDue())
        keys = keysFor(alg.toString(), kid);
    const bool signedByIssuer = std::any_of(keys.cbegin(), keys.cend(), [&token, &alg](const OidcKey *key) {
        return signatureFits(*key, alg.toString(), token->signingInput, token->signature);
    });
    // Its key may be in the keys being fetched (a token checked meanwhile).
    if (!signedByIssuer && keys.empty() && m_refreshing)
        return {false, {}, QStringLiteral("The keys of %1 are being fetched; ask again").arg(m_config.issuer), true};
    if (!signedByIssuer)
        return {false, {}, QStringLiteral("The token isn't signed by a key of %1").arg(m_config.issuer)};
    problem = claimsProblem(token->claims, m_config, m_clock.now());
    if (!problem.isEmpty())
        return {false, {}, problem};
    return {true, token->claims.value("sub").toString(), {}};
}

bool OidcVerifier::installKeys(const QJsonObject &set, QString *error) {
    if (!set.value("keys").isArray()) {
        *error = QStringLiteral("The key set isn't a JWKS");
        return false;
    }
    const QJsonArray list = set.value("keys").toArray();
    std::vector<std::unique_ptr<OidcKey>> keys;
    keys.reserve(static_cast<std::size_t>(list.size()));
    for (const auto &jwk : list)
        if (std::unique_ptr<OidcKey> key = keyOf(jwk.toObject()))
            keys.push_back(std::move(key));
    // None usable is still the issuer's word: the keys it had are withdrawn.
    if (keys.empty() && !list.isEmpty())
        *error = QStringLiteral("The key set has no RS256 or ES256 keys");
    m_keys = std::move(keys);
    return true;
}

bool OidcVerifier::loadCache() {
    QFile file(m_config.jwksCacheFile);
    if (m_config.jwksCacheFile.isEmpty() || !file.open(QIODevice::ReadOnly))
        return false;
    const std::optional<QJsonObject> kept = objectOf(file.read(MaxDocument + 1));
    // Only what was fetched for this issuer, from the same keys' URL.
    if (!kept || !kept->value("issuer").isString() || kept->value("issuer").toString() != m_config.issuer
        || !kept->value("jwksUrl").isString() || kept->value("jwksUrl").toString() != m_config.jwksUrl
        || !kept->value("jwks").isObject())
        return false;
    QString problem;
    return installKeys(kept->value("jwks").toObject(), &problem);
}

bool OidcVerifier::discover(QString *error) {
    const std::optional<QByteArray> body = m_fetcher.get(discoveryUrl(m_config.issuer), error);
    if (!body)
        return false;
    const std::optional<QJsonObject> doc = body->size() > MaxDocument ? std::nullopt : objectOf(*body);
    if (!doc) {
        *error = QStringLiteral("%1's discovery document isn't JSON").arg(m_config.issuer);
        return false;
    }
    // OpenID Connect Discovery 1.0, 4.3: the document is the issuer's own.
    if (doc->value("issuer").toString() != m_config.issuer) {
        *error = QStringLiteral("%1's discovery document names another issuer").arg(m_config.issuer);
        return false;
    }
    const QUrl url(doc->value("jwks_uri").toString());
    if (!oidcFetchable(url)) {
        *error = QStringLiteral("%1's discovery document has no https jwks_uri").arg(m_config.issuer);
        return false;
    }
    m_jwksUrl = url;
    return true;
}

std::optional<QByteArray> OidcVerifier::fetchKeys(QString *error) {
    const bool fresh = m_jwksUrl.isEmpty();
    if (fresh && !discover(error))
        return std::nullopt;
    std::optional<QByteArray> jwks = m_fetcher.get(m_jwksUrl, error);
    if (jwks || fresh || !m_config.jwksUrl.isEmpty())
        return jwks;
    // A discovered URL that no longer answers: the issuer may have moved its keys.
    m_jwksUrl.clear();
    if (!discover(error))
        return std::nullopt;
    return m_fetcher.get(m_jwksUrl, error);
}

void OidcVerifier::writeCache(const QJsonObject &set, QString *error) const {
    if (m_config.jwksCacheFile.isEmpty())
        return;
    const QByteArray kept =
        QJsonDocument(QJsonObject{{"issuer", m_config.issuer}, {"jwksUrl", m_config.jwksUrl}, {"jwks", set}})
            .toJson(QJsonDocument::Compact);
    QSaveFile cache(m_config.jwksCacheFile);
    if (!cache.open(QIODevice::WriteOnly) || cache.write(kept) != kept.size() || !cache.commit())
        *error = QStringLiteral("Can't write the key cache %1").arg(m_config.jwksCacheFile);
}

bool OidcVerifier::refresh(QString *error) {
    if (m_refreshing) {
        *error = QStringLiteral("The keys are being fetched already");
        return false;
    }
    m_refreshing = true;
    m_lastRefresh = m_clock.now();
    const std::shared_ptr<void> done(nullptr, [this](void *) { m_refreshing = false; });
    const std::optional<QByteArray> jwks = fetchKeys(error);
    if (!jwks)
        return false;
    const std::optional<QJsonObject> set = jwks->size() > MaxDocument ? std::nullopt : objectOf(*jwks);
    if (!set) {
        *error = QStringLiteral("The key set isn't a JWKS");
        return false;
    }
    error->clear();
    if (!installKeys(*set, error))
        return false;
    writeCache(*set, error);
    return true;
}

bool OidcVerifier::refreshIfDue() {
    if (m_refreshing || (m_lastRefresh && m_clock.now() - *m_lastRefresh < Cooldown))
        return false;
    QString problem;
    return refresh(&problem);
}

void OidcVerifier::refreshPeriodically() {
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] {
        QString problem;
        if (!refresh(&problem))
            QTextStream(stderr) << "allot hub: can't fetch the OIDC keys: " << problem << Qt::endl;
        else if (!problem.isEmpty())
            QTextStream(stderr) << "allot hub: the OIDC keys are in, but: " << problem << Qt::endl;
    });
    m_timer.start(RefreshEvery);
}

HubCaller OidcAuthorizer::access(const QHttpServerRequest &request, const std::vector<HubAction> &actions) const {
    const QByteArray header = request.headers().value(QHttpHeaders::WellKnownHeader::Authorization).toByteArray();
    const QByteArray scheme = "Bearer ";
    const QByteArray token = header.mid(scheme.size()).trimmed();
    const bool readOnly =
        std::all_of(actions.cbegin(), actions.cend(), [](HubAction action) { return action == HubAction::Read; });
    if (!header.startsWith(scheme) || token.isEmpty() || token.startsWith("alk_") || !readOnly)
        return {};
    const OidcVerifier::Result result = m_verifier->verify(token);
    if (!result.valid) {
        HubCaller unknown;
        unknown.reason = result.error;
        unknown.retryable = result.retryable;
        return unknown;
    }
    return {HubCaller::Verdict::Allowed, "oidc:" + result.subject, {}, {}, {}};
}

QString OidcAuthorizer::needed() const {
    return QStringLiteral("A valid key or OIDC token is needed: Authorization: Bearer alk_… or Bearer <JWT>");
}
