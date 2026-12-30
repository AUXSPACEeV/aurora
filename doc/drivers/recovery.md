# Recovery Drivers

The recovery driver class provides a hardware-agnostic API for
arming, triggering, and sensing recovery channels.
There is also a `recovery-shell` integration for interactive recovery testing.

## Configuration

| Option | Default | Description |
| --- | --- | --- |
| `CONFIG_RECOVERY_INIT_PRIORITY` | 80 | Kernel init priority for recovery driver instances. |
| `CONFIG_RECOVERY_SHELL` | y | Activate the shell integration for recovery drivers. Needs `CONFIG_RECOVERY` and `CONFIG_SHELL`, and is **on by default** when both are enabled. |

## Shell Commands

Enabling `CONFIG_RECOVERY_SHELL` registers the `recovery` command group for
interactive bring-up, bench testing and ground-checkouts of recovery channels.
All channel commands take a devicetree device name and a numeric channel
index.

| Command | Description |
| --- | --- |
| `recovery devices` | List all ready recovery devices and their channel counts. |
| `recovery channels <device>` | List the channel indices of `<device>`. |
| `recovery state <device>` | For every channel, print capacitor voltage and sense voltage (in mV). |
| `recovery arm <device> <channel>` | Arm a recovery channel. |
| `recovery disarm <device> <channel>` | Disarm a recovery channel. |
| `recovery trigger <device> <channel>` | Fire a recovery channel. The channel must be armed. |
| `recovery secure <device> <channel>` | Turn off the trigger and disarm a channel. It is only shorted on boards with `short-gpios`, see {ref}`Securing a channel <recovery-secure>`. |
| `recovery sense <device> <channel>` | Read the sense-ADC of a channel (mV). |
| `recovery cap <device> <channel>` | Read the firing-capacitor voltage of a channel (mV). |

:::{warning}
`recovery trigger` will fire a recovery channel. Only use this
command with igniters disconnected or in an explicitly safe test
configuration.
:::

(recovery-secure)=
## Securing a Channel

`recovery secure` and {c:func}`recovery_secure` do the following for one channel:

1. Turn off the trigger output.
2. Turn off the charge output, if the board has `cap-gpios`.
3. Short the channel, **only if the board has `short-gpios`**.
4. Disarm the channel. If all channels share one arm output, it is only turned
   off once **no channel** is armed anymore.

No board in this repository currently defines `short-gpios`.

```{danger}
**On µMeter, `recovery secure` does not short the channel or discharge the
capacitor**, even though the shell prints `secured (shorted)`. It only turns
off the trigger and disarms the channel.

Both µMeter channels also share one arm output. Securing one channel does
**not** stop charging while the other one is still armed, so always secure
both:

    recovery secure recovery_0 0
    recovery secure recovery_0 1

Even then, the capacitor can still be charged. The same is true for
`recovery disarm` and for returning to `IDLE`. Treat the board as charged until
you have measured that it is not.
```

## API-Reference

```{eval-rst}
.. doxygengroup:: drivers_recovery
   :content-only:
```

## Operations

```{doxygengroup} drivers_recovery_ops
   :content-only:
```
