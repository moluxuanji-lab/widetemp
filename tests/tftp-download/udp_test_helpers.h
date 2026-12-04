// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QUdpSocket>

inline bool noUdpPayload(QUdpSocket &socket)
{
    if (!socket.hasPendingDatagrams())
        return true;
#ifdef Q_OS_WIN
    // A test probe sent to a deliberately closed loopback peer can produce
    // WSAECONNRESET (ICMP port unreachable), surfaced as pending with 0 bytes.
    // Reject every actual datagram, including a genuine zero-length datagram.
    if (socket.pendingDatagramSize() == 0) {
        char byte = 0;
        if (socket.readDatagram(&byte, 1) == -1 &&
            socket.error() == QAbstractSocket::ConnectionRefusedError)
            return !socket.hasPendingDatagrams();
    }
#endif
    return false;
}
