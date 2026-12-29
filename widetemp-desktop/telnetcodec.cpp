// SPDX-License-Identifier: GPL-3.0-or-later
#include "telnetcodec.h"

namespace {
constexpr unsigned char Iac = 255, Dont = 254, Do = 253, Wont = 252, Will = 251;
constexpr unsigned char Sb = 250, Se = 240, Echo = 1, SuppressGoAhead = 3;
}

TelnetCodec::Input TelnetCodec::receive(const QByteArray &bytes)
{
    Input input;
    for (unsigned char ch : bytes) {
        switch (state) {
        case Data:
            if (ch == Iac) {
                state = Command;
                break;
            }
            if (!afterCr || ch != 0)
                input.text += char(ch);
            afterCr = ch == '\r';
            break;
        case Command:
            state = Data;
            if (ch == Iac) {
                input.text += char(Iac);
                afterCr = false;
            } else if (ch == Sb) {
                state = Subnegotiation;
            } else if (ch >= Will && ch <= Dont) {
                verb = ch;
                state = Option;
            }
            break;
        case Option: {
            // RT-Thread repeats WILL ECHO after DO ECHO. Never acknowledge an
            // already enabled option again (RFC 854).
            const bool remote = verb == Will || verb == Wont;
            const bool enable = verb == Will || verb == Do;
            bool *enabled = nullptr;
            if (ch == SuppressGoAhead)
                enabled = remote ? &remoteSga : &localSga;
            else if (remote && ch == Echo)
                enabled = &remoteEcho;
            if (enabled ? *enabled != enable : enable) {
                const bool accept = enabled && enable;
                const auto answer = remote ? (accept ? Do : Dont) : (accept ? Will : Wont);
                input.reply += char(Iac);
                input.reply += char(answer);
                input.reply += char(ch);
                if (enabled)
                    *enabled = enable;
            }
            state = Data;
            break;
        }
        case Subnegotiation:
            if (ch == Iac)
                state = Subcommand;
            break;
        case Subcommand:
            state = ch == Se ? Data : Subnegotiation;
            break;
        }
    }
    return input;
}

QByteArray TelnetCodec::encode(const QByteArray &text)
{
    QByteArray data;
    data.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        const char ch = text.at(i);
        data += ch;
        if (ch == char(Iac))
            data += ch;
        else if (ch == '\r' && (i + 1 == text.size() || text.at(i + 1) != '\n'))
            data += '\0';
    }
    return data;
}
