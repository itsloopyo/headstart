// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vrising_users.h"

namespace uht::unity::vrising {

ServerUsers Count(const std::function<Entry(int index, std::uint64_t& id, std::string& why)>& at) {
    ServerUsers users;
    for (int i = 0; i < kMaxUsers; ++i) {
        std::string why;
        std::uint64_t id = 0;
        switch (at(i, id, why)) {
            case Entry::End:
                if (i == 0) {
                    users.why = "the server's user list is empty";
                    return users;
                }
                users.read = true;
                return users;
            case Entry::Connected:
                if (++users.connected == 1) users.only = id;
                else users.only = 0;
                break;
            case Entry::Away: break;
            case Entry::Unreadable:
                users.connected = 0;
                users.only = 0;
                users.why = why;
                return users;
        }
    }
    users.connected = 0;
    users.only = 0;
    users.why = "the server's user list runs past " + std::to_string(kMaxUsers) + " users";
    return users;
}

bool Alone(const ServerUsers& users, std::uint64_t self) { return users.read && users.connected == 1 && self != 0 && users.only == self; }

}  // namespace uht::unity::vrising
