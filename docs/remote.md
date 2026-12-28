# Control Studio from a phone

[简体中文](remote.zh-CN.md) · [Control API](control-api.md) · [OpenAPI](control-api.openapi.json)

Keep a game in the foreground. Pin your microphone, game, chat and program bus under **Favorites**. Studio still owns capture, mixing and playback. This version sends controls and readings only. Native Android, phone microphones, monitor returns and recording are future work.

## Rehearse on the PC first

1. Install Node.js 24. Save your work and quit any existing Studio instance. Run `Start-Remote.cmd` from the extracted desktop package and press **Enter** for loopback only. Keep the launcher open. The standalone `FaderWeave.exe` still runs without Node or a remote listener.
2. Choose **Interview → Phone → Create invite**. This starts the listener. Interview uses synthetic audio with real devices closed.
3. On this PC, open the displayed address in a browser. Expand **Enter invite manually** in Studio, enter the invitation and a short device name on the page, then request pairing. A phone cannot reach the PC's loopback address.
4. Compare all six digits on both screens. On the PC, select just the guest channel and choose **Codes match · Approve**. Leave all channels unchecked for read-only access. The browser sees no channels before approval.
5. Mute the guest and check the remaining paths in the graph. Use the trim buttons for 1 dB steps. You can minimize Studio. Lock prevents accidental touches and can be undone on the phone.

## Connect a real phone

Use a trusted private network with peer connectivity and an **HTTPS certificate trusted by the phone for this exact address**. Scanning a code cannot establish TLS trust. Stop on certificate warnings and use local rehearsal until trust is available.

- Ask your existing private CA for a server certificate with a DNS SAN that resolves on the phone to the selected adapter. For direct IP access, request the exact adapter IP as an IP SAN. An existing trusted domain certificate with private DNS also works. No public listener, port forwarding, cloud relay or GitHub Pages site is needed.
- Prepare a PEM chain with the leaf first and a matching unencrypted PEM private key. Keep the key readable only by the launching user, outside the checkout, synced folders and package. Never transfer it to the phone. The launcher asks for file paths only.
- Pick the private IPv4 adapter on an existing Wi-Fi, Ethernet or USB tether network. The app does not set up tethering, install trust roots, edit firewall rules or change default devices.

Run `Start-Remote.cmd`, choose **2**, select the adapter number and enter the certificate's DNS name or press Enter for an IP certificate. Enter the paths to the chain and key. Choose **Interview** or review and start a real mix. Choose **Phone → Create invite**, scan with the phone's camera and complete step 4 in the browser. Pair each device separately before sharing your screen.

For a scripted launch, set the following PowerShell variables locally. Omit `--host` for an IP certificate.

```powershell
.\Start-Remote.cmd --bind $AdapterIPv4 --host $DnsName --cert "$ChainPath" --key "$KeyPath" --port 8765
```

## Manage access

- Each invite lasts 90 seconds and works once. Replace it to invalidate an unused one. You have 60 seconds to approve a request. Keep the QR, fragments, codes, aliases and network traces private.
- Up to four devices can see assigned aliases, path counts, mute, gain and levels. Checked channels allow mute **and unmute** plus trim. Input meters are pre-mute. Open paths show local routing. Verify actual sound at the receiver separately.
- Choose **Revoke** for one device or **End remote access** for all devices and the listener. Mixing continues. Closing the dialog alone keeps access active. Pair again after a refresh or connection loss. Stopping the mix, exiting Studio or reaching four hours ends all access.
- If unreachable, verify LAN mode, the active invitation, interface, DNS and certificate. Guest networks may isolate peers. If a firewall blocks access, review a rule limited to this program, port and trusted peers on the private network. Leave the firewall enabled.
- For read-only channels, revoke and pair again with the intended grants. If another operator makes an edit first, wait for the current view and try again. Uncertain changes are never replayed automatically.
