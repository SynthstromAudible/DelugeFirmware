/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "midi/connection.h"
#include "midi/device.h"
#include "midi/endpoint.h"
#include "midi/protocol/group_protocol.h"

#include <array>
#include <cstdint>
#include <optional>

#include <cppspec.hpp>

using namespace deluge::midi;

// clang-format off
describe connection("deluge::midi::Connection", $ {
	it("attaches an endpoint's cables and detaches them", _ {
		Endpoint endpoint{EndpointKind::UsbDownstream, "Twin", 1, 2};
		Device first = Device::hosted(endpoint, 0, false);
		Device second = Device::hosted(endpoint, 1, false);
		GroupProtocol first_group;
		GroupProtocol second_group;
		const std::array<Connection::Cable, 2> cables{{
		    {.device = &first, .group = &first_group, .may_send = true},
		    {.device = &second, .group = &second_group, .may_send = true},
		}};
		Connection connection{4};
		expect(connection.endpoint()).to_be_null();
		connection.attach(endpoint, cables);
		expect(connection.endpoint()).to_equal(static_cast<const Endpoint*>(&endpoint));
		expect(int{connection.cable_count()}).to_equal(2);
		const std::optional<GroupRef> ref = connection.ref(1);
		expect(ref.has_value()).to_be_true();
		expect(&ref->device()).to_equal(&second);
		expect(&ref->group()).to_equal(&second_group);
		expect(ref->reply_route()).to_equal(std::optional<Route>{Route{.port = 4, .group = 1, .may_send = true}});
		expect(connection.cable(2)).to_be_null();

		connection.detach();
		expect(connection.endpoint()).to_be_null();
		expect(connection.cable(0)).to_be_null();
		expect(int{connection.cable_count()}).to_equal(0);
		expect(int{connection.port()}).to_equal(4);
	});

	it("replies on cable 0 for a cable the Deluge may not send on, else nowhere", _ {
		Endpoint endpoint{EndpointKind::UsbDownstream, "In only", 1, 2};
		Device first = Device::hosted(endpoint, 0, false);
		Device second = Device::hosted(endpoint, 1, false);
		GroupProtocol first_group;
		GroupProtocol second_group;
		Connection connection{3};
		const std::array<Connection::Cable, 2> one_out{{
		    {.device = &first, .group = &first_group, .may_send = true},
		    {.device = &second, .group = &second_group, .may_send = false},
		}};
		connection.attach(endpoint, one_out);
		expect(connection.ref(1)->reply_route())
		    .to_equal(std::optional<Route>{Route{.port = 3, .group = 0, .may_send = true}});
		const std::array<Connection::Cable, 2> none_out{{
		    {.device = &first, .group = &first_group, .may_send = false},
		    {.device = &second, .group = &second_group, .may_send = false},
		}};
		connection.attach(endpoint, none_out);
		expect(connection.ref(1)->reply_route())
		    .to_equal(std::optional<Route>{Route{.port = 3, .group = 1, .may_send = false}});
	});

	it("has no ref for a cable without a group", _ {
		Endpoint endpoint{EndpointKind::UsbDownstream, "One", 1, 2};
		Device device = Device::hosted(endpoint, 0, false);
		const std::array<Connection::Cable, 1> cables{{{.device = &device, .group = nullptr, .may_send = false}}};
		Connection connection{2};
		connection.attach(endpoint, cables);
		expect(connection.cable(0)).not_().to_be_null();
		expect(connection.ref(0).has_value()).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(connection);
