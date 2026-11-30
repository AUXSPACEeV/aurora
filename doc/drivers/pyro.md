# Pyro Drivers

The pyrotechnic ignition driver class provides a hardware-agnostic API for
arming, triggering, and sensing pyro channels.
There is also a `pyro-shell` integration for interactive pyro testing.

## Configuration

| Option | Default | Description |
| --- | --- | --- |
| `CONFIG_PYRO_INIT_PRIORITY` | 80 | Kernel init priority for pyro driver instances. |
| `CONFIG_PYRO_SHELL` | y | Activate the shell integration for pyro drivers. Needs `CONFIG_PYRO` and `CONFIG_SHELL`, and is **on by default** when both are enabled. |

## Shell Commands

Enabling `CONFIG_PYRO_SHELL` registers the `pyro` command group for
interactive bring-up, bench testing and ground-checkouts of pyro channels.
All channel commands take a devicetree device name and a numeric channel
index.

| Command | Description |
| --- | --- |
| `pyro devices` | List all ready pyro devices and their channel counts. |
| `pyro channels <device>` | List the channel indices of `<device>`. |
| `pyro state <device>` | For every channel, print capacitor voltage and sense voltage (in mV). |
| `pyro arm <device> <channel>` | Arm a pyro channel. |
| `pyro disarm <device> <channel>` | Disarm a pyro channel. |
| `pyro trigger <device> <channel>` | Fire a pyro channel. The channel must be armed. |
| `pyro secure <device> <channel>` | Turn off the trigger and disarm a channel. It is only shorted on boards with `short-gpios`, see {ref}`Securing a channel <pyro-secure>`. |
| `pyro sense <device> <channel>` | Read the sense-ADC of a channel (mV). |
| `pyro cap <device> <channel>` | Read the firing-capacitor voltage of a channel (mV). |

:::{warning}
`pyro trigger` will fire a live pyrotechnic channel. Only use this
command with igniters disconnected or in an explicitly safe test
configuration.
:::

(pyro-secure)=
## Securing a Channel

`pyro secure` and {c:func}`pyro_secure` do the following for one channel:

1. Turn off the trigger output.
2. Turn off the charge output, if the board has `cap-gpios`.
3. Short the channel, **only if the board has `short-gpios`**.
4. Disarm the channel. If all channels share one arm output, it is only turned
   off once **no channel** is armed anymore.

No board in this repository currently defines `short-gpios`.

```{danger}
**On µMeter, `pyro secure` does not short the channel or discharge the
capacitor**, even though the shell prints `secured (shorted)`. It only turns
off the trigger and disarms the channel.

Both µMeter channels also share one arm output. Securing one channel does
**not** stop charging while the other one is still armed, so always secure
both:

    pyro secure pyro_0 0
    pyro secure pyro_0 1

Even then, the capacitor can still be charged. The same is true for
`pyro disarm` and for returning to `IDLE`. Treat the board as charged until
you have measured that it is not.
```

## API-Reference

```{eval-rst}
.. doxygengroup:: drivers_pyro
   :content-only:
```

## Operations

```{doxygengroup} drivers_pyro_ops
   :content-only:
```
