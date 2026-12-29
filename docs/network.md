---
title: "Network"
description: "The IP settings of the image for the real Mac, how to use another network, the BlueSCSI WiFi, diagnostics on the Mac, troubleshooting and packet capture."
---

# Network

The Mac reaches the network through the
[BlueSCSI](glossary.md#bluescsi) v2 WiFi, which appears as a
[DaynaPORT](glossary.md#daynaport) Ethernet adapter on SCSI ID 4 (the file
`NE4.hda` on the SD card, [Hardware setup](hardware.md#sd-card)). This page
shows how to set the addresses, join a WiFi network and find a network
problem. The drivers are described in [SCSI and DaynaPORT](scsi-net.md).

**Status:** <span class="status-hw">real Mac</span> A static address:
ping, `opencode`, `zweb`, MCUmgr.
<span class="status-emu">emulator</span> DHCPv4, DNS, packet capture.

## Addresses

=== "The real Mac"

    The `mac_classic` image has a static IPv4 address and does not start
    DHCP at boot. The following table lists the values; they are the
    network block at the end of
    [`app/zephyr-mac/boards/mac_classic.conf`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/app/zephyr-mac/boards/mac_classic.conf).

    | Setting | Option | Value |
    |---|---|---|
    | Address of the Mac | `CONFIG_MAC_NET_STATIC_IPV4_ADDR` | 10.0.0.14 |
    | Netmask | `CONFIG_MAC_NET_STATIC_IPV4_NETMASK` | 255.0.0.0 (/8) |
    | Gateway | `CONFIG_MAC_NET_STATIC_IPV4_GW` | 10.0.0.1 |
    | DNS server | `CONFIG_DNS_SERVER1` | 10.0.0.1 |
    | The PC with macterm | `CONFIG_MACCON_SERVER` | 10.0.0.3 (port 2323) |
    | The PC with zwebproxy | `CONFIG_MAC_WEB_PROXY_HOST` | 10.0.0.3 (port 8023) |

    These addresses are the example setup: the network 10.0.0.0/8 with
    the router at 10.0.0.1 and the PC at 10.0.0.3. Your network most
    likely differs: see [Another network](#another-network). The address
    of the Mac must be free in the network and inside its subnet.
    `dayna wifi` shows the subnet and warns when the gateway is outside
    it.

=== "Snow"

    The `mac_se` emulator image (`emu.conf`) uses DHCPv4 from Snow's NAT.
    The network is 10.0.0.0/8; gateway, DHCP and DNS are at 10.0.0.1, and
    macterm and zwebproxy on the host are reached at that address
    ([Emulator](emulator.md#networking)).

### Another network

To use another network for good, write the six options of the table above
with your values into a file of your own, add it to the build after
`release.conf` and build again:

```shell
west build -p -b mac_classic app/zephyr-mac -d build/hw -- "-DEXTRA_CONF_FILE=release.conf;<my-network.conf>"
```

`<my-network.conf>` is the absolute path of that file. To change the
settings until the next reboot, use the shell. In the following steps
`192.168.1.x` stands for your network.

1. Remove the static address and add the new one:

    ```console
    mac:~$ net ipv4 del 1 10.0.0.14
    mac:~$ net ipv4 add 1 192.168.1.42 255.255.255.0
    mac:~$ net ipv4 gateway 1 192.168.1.1
    mac:~$ netcfg dns 192.168.1.1
    ```

    To use DHCP, run `net dhcpv4 client start 1` after the first line
    and skip the other three.

2. Name the PC when you start the programs:

    ```console
    mac:~$ opencode 192.168.1.10 2323
    mac:~$ zweb -p 192.168.1.10:8023
    ```

You should see the new address in `net iface`. The addresses given to
`opencode` and `zweb` stay until the next reboot.

The PC side (macterm and zwebproxy) is in
[Hardware setup](hardware.md#the-pc); the Windows firewall rules are on the
pages of the two programs ([opencode terminal](maccon.md#windows-firewall-wsl2),
[Web browser](zweb.md#windows-firewall-wsl2)).

## WiFi

The BlueSCSI joins the network named in `bluescsi.ini` at power-on. After a
drop it retries only 5 times (after 10 s up to 160 s). `log.txt` on the SD
card shows the outcome: `Successfully connected`, `not found`,
`authentication failure`, `Disassociated` or `Wi-Fi reconnection limit
reached`.

!!! tip "Phone hotspot"

    Switch on the 2.4 GHz or compatibility mode of the hotspot (the WiFi
    of the BlueSCSI is 2.4 GHz only). If the phone shows its network only
    while the hotspot settings are open, keep that page open while the Mac
    boots.

To join a network without a power cycle:

```console
mac:~$ dayna wifi join "<ssid>" <password>
```

`<ssid>` and `<password>` are the name and the password of the network. A
join from the shell is probably not saved to the card; `bluescsi.ini`
remains the permanent setting. `dayna wifi` shows the SSID, the signal and
the channel. The BSSID can read as zero with this firmware while the Mac is
connected.

!!! warning "The password is visible while you type"

    `dayna wifi join` takes the password as a plain argument on the Mac
    screen.

## Diagnostics

The following table lists the commands that show the state of the network
on the Mac. Their arguments are in [Shell commands](shell-commands.md).

| Command | What it shows |
|---|---|
| `dayna wifi` | SSID, signal, channel, IPv4 settings, subnet check |
| `dayna status` | driver state, read and error counters, kinds of received frames, CRC errors |
| `net iface` | address, netmask, gateway |
| `net route` | IPv4 routes (the default route through the gateway) |
| `net arp` | resolved neighbours |
| `net stats` | IPv4, ICMP, UDP and TCP counters |
| `scsi scan` | devices on the SCSI bus |
| `scsi stats` | statistics of the SCSI host (timeouts, bus resets) |
| `mac info` | RAM, ROM, boot information, screen, SCSI |

!!! note "Ping"

    A ping from the Mac to a Windows PC fails while the firewall drops
    ICMP, and a gateway does not always answer pings. Test from the PC
    instead: `ping 10.0.0.14` in the example setup. To let the Mac
    ping a Windows PC, run this once in an administrator PowerShell:

    ```powershell
    New-NetFirewallRule -DisplayName "ICMPv4 echo in" -Direction Inbound -Protocol ICMPv4 -IcmpType 8 `
      -Action Allow
    ```

## Troubleshooting

The following table lists common symptoms.

| Symptom | Check |
|---|---|
| `dayna status` shows `present 0` | `NE4.hda` is missing, or another image uses ID 4. |
| `dayna wifi` shows no SSID | The WiFi is not joined: [WiFi](#wifi). |
| `rx 0`, no replies | First the WiFi, then the IP settings (`net iface`, `net route`), then a ping from the PC. |
| `opencode` stays in `CONNECTING` | Is macterm running? Are the [firewall rules](maccon.md#windows-firewall-wsl2) in place? Is it the right PC (`opencode <host>`)? |
| `zweb` reports `cannot resolve` | Set a DNS server with `netcfg dns`, or name the proxy by its IPv4 address. |

Symptoms before the shell appears are in
[First boot](first-boot.md#if-it-does-not-boot). The messages of `zweb` are
in [Web browser](zweb.md#messages).

## Packet capture

The Mac can copy every frame that it sends and receives to the PC, wrapped
in IPv4-in-IPv4 and UDP port 4242. In the example setup:

```console
mac:~$ net capture setup 10.0.0.3 192.0.2.1 192.0.2.2
mac:~$ net capture enable 1
mac:~$ net capture disable
mac:~$ net capture cleanup
```

The first two commands start the capture, the last two stop it. In
Wireshark on the WiFi adapter of the PC, use the filter
`ip.addr == 10.0.0.14 && ip.proto == 4`. Wireshark sees the packets
before the Windows firewall does.
