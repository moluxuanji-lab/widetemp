// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>

// Passive Telnet client. Keep protocol state across arbitrary TCP read boundaries.
class TelnetCodec
{
public:
    struct Input { QByteArray text, reply; };
    Input receive(const QByteArray &bytes);
    static QByteArray encode(const QByteArray &text);

private:
    enum State { Data, Command, Option, Subnegotiation, Subcommand } state = Data;
    unsigned char verb = 0;
    bool remoteEcho = false;
    bool remoteSga = false;
    bool localSga = false;
    bool afterCr = false;
};
