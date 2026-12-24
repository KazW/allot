#pragma once

#include <QString>

class QSslConfiguration;

// Puts the certificate (and any chain after it) and its private key, two PEM
// files, in `tls`: the hub's own, or a client's. False, with the reason, when
// one can't be read or they don't belong together. The reason names the files
// and never says what is in them.
[[nodiscard]] bool loadCertificate(const QString &certFile, const QString &keyFile, QSslConfiguration *tls,
                                   QString *error);
