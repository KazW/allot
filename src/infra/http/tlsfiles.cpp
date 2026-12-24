#include "infra/http/tlsfiles.h"

#include <QByteArray>
#include <QFile>
#include <QList>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <memory>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

namespace {
// Whether the private key in PEM is the certificate's own. Qt takes a key and
// a certificate that don't belong together, and every handshake then fails: a
// certificate renewed before its key is written is that, for a moment.
bool keyFits(const QSslCertificate &certificate, const QByteArray &keyPem) {
    using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;
    const QByteArray certificatePem = certificate.toPem();
    const Bio certificateBio(BIO_new_mem_buf(certificatePem.constData(), static_cast<int>(certificatePem.size())),
                             &BIO_free);
    const Bio keyBio(BIO_new_mem_buf(keyPem.constData(), static_cast<int>(keyPem.size())), &BIO_free);
    if (!certificateBio || !keyBio)
        return false;
    // No passphrase: a key that needs one isn't asked for one on the terminal.
    pem_password_cb *const none = [](char * /*buffer*/, int /*size*/, int /*writing*/, void * /*data*/) { return 0; };
    const std::unique_ptr<X509, decltype(&X509_free)> x509(
        PEM_read_bio_X509(certificateBio.get(), nullptr, none, nullptr), &X509_free);
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        PEM_read_bio_PrivateKey(keyBio.get(), nullptr, none, nullptr), &EVP_PKEY_free);
    return x509 && key && X509_check_private_key(x509.get(), key.get()) == 1;
}
}  // namespace

bool loadCertificate(const QString &certFile, const QString &keyFile, QSslConfiguration *tls, QString *error) {
    const QList<QSslCertificate> chain = QSslCertificate::fromPath(certFile, QSsl::Pem);
    if (chain.isEmpty()) {
        *error = QStringLiteral("Can't read the certificate %1").arg(certFile);
        return false;
    }
    QFile file(keyFile);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Can't read the key %1").arg(keyFile);
        return false;
    }
    const QByteArray pem = file.readAll();
    QSslKey key(pem, QSsl::Ec);
    if (key.isNull())
        key = QSslKey(pem, QSsl::Rsa);
    if (key.isNull()) {
        *error = QStringLiteral("%1 isn't an EC or RSA private key in PEM").arg(keyFile);
        return false;
    }
    if (!keyFits(chain.first(), pem)) {
        *error = QStringLiteral("The key %1 isn't the certificate %2's").arg(keyFile, certFile);
        return false;
    }
    tls->setLocalCertificateChain(chain);
    tls->setPrivateKey(key);
    return true;
}
