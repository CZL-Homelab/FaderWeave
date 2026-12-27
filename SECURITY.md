# Local access and reporting

FaderWeave is intended to run on a trusted workstation. Keep the browser service and Hydra Remote on loopback. Avoid forwarding the ports or exposing them through a reverse proxy. The observer uses the upstream code only to authenticate to a local Hydra process. A different program listening on that port could receive the code. Verify the local listener before connecting.

The full launch URL grants read access to channel names, source descriptions and mix activity for that run. Keep it out of screenshots, logs and public reports. Stop the terminal with **Ctrl+C** to invalidate it. If a Hydra access code was exposed, replace it in Hydra and reconnect.

[MCP inspection](docs/mcp.md) is opt-in. Clients can record or forward the returned settings, routings and activity. Keep `.private` outside synced or shared folders and restrict access to your OS account.

For a vulnerability, use GitHub's **Report a vulnerability** option in the repository's Security tab if available. Otherwise, request a private reporting channel from the maintainers without publishing sensitive details. Include affected versions and a minimal synthetic reproduction. Do not attach real session files, credentials, raw Remote messages or audio recordings.
