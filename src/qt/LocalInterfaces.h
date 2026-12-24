#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>

namespace serialctl::qt {

// Enumerates local IPv4 addresses sorted with the primary outbound physical LAN
// interface first, followed by secondary interfaces and "127.0.0.1" at the end.
QStringList prioritizedIpv4Interfaces();

// Returns the preferred default outbound IPv4 address (or "127.0.0.1" if offline).
QString defaultOutboundIpv4();

// Windows DPAPI local-user protection helpers (no-op fallback on non-Windows).
QByteArray protectLocalSecret(const QByteArray& plain, const char* purpose);
QByteArray unprotectLocalSecret(const QByteArray& blob, const char* purpose);

} // namespace serialctl::qt
