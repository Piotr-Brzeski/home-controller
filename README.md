# Home Controller
Smart home controller.

## Build
Use [XcodeGen](https://github.com/yonaskolb/XcodeGen) to generate Xcode project
or [NinjaGen](https://github.com/Piotr-Brzeski/NinjaGen) to generate ninja build file.

## Configuration

Example of configuration file:
```
{
	"dirigera":
	{
		"address": "127.0.0.2",
		"access_token": "klucz"
	},
	"tradfri":
	{
		"address": "127.0.0.3",
		"identity": "name",
		"key": "klucz"
	},
	"link":
	{
		"port": 1234
	},
	"devices":
	[
		{
			"name": "LampSwitch",
			"type": "button",
			"number": 1
		}
	],
	"operations":
	[
		{
			"name": "Toggle Office Lamp",
			"type": "toggle",
			"device": "Office Lamp 4"
		}
	],
	"commands":
	[
		{
			"device": "LampSwitch",
			"state": "click",
			"operation": "Toggle Office Lamp"
		}
	]
}
```

## Devices controlled through zigbee2mqtt

Bulbs are detected automatically from the zigbee2mqtt device list and are referenced
in the configuration by their zigbee2mqtt `friendly_name`.

Supported models:

| Model | Brightness levels |
|-------|-------------------|
| IKEA TRADFRI bulb GU10 WS (400lm, 345lm) | 0-7 |
| Aqara Dual Relay T2 (`lumi.switch.acn047`), each channel | 0-1 (off/on) |

### Multi-channel devices

Each channel of a multi-channel device (e.g. Aqara Dual Relay T2) is a separate bulb
named `<friendly_name>/<endpoint>`, following the zigbee2mqtt endpoint naming convention.
For a relay with `friendly_name` "Kitchen Relay" these are:

- `Kitchen Relay/l1` - first channel,
- `Kitchen Relay/l2` - second channel.

A channel is controlled only when it is listed in a group. Each channel used
independently needs its own group:
```
"groups":
[
	{
		"name": "KitchenLight",
		"devices": ["Kitchen Relay/l1"]
	},
	{
		"name": "KitchenCounterLight",
		"devices": ["Kitchen Relay/l2"]
	}
]
```

Required settings of the Aqara Dual Relay T2 in zigbee2mqtt:

- `interlock`: `OFF` (otherwise switching one channel on switches the other off),
- `mode`: `power` (relay controls the load),
- `operation_mode_l1` / `operation_mode_l2`: `control_relay` for each used channel
  (in `decoupled` mode the wall switch input does not control the relay),
- `friendly_name` without `#` and `+` characters (MQTT wildcards).

`interlock`, `mode` and `operation_mode` of used channels of every used relay are verified
at start (they are never changed).
If they are not correct, or the relay does not report them within 10 seconds,
start fails with an exception.
