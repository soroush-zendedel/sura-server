# Security and privacy

Keep the service on loopback or a trusted private network. The administrative
key covers selected operations only. The synthesis and debug sockets, health
checks and discovery routes can expose service details, paths or turn text.
See the [interface reference](docs/interface-reference.md) for individual
routes and the [README](README.md) for deployment boundaries.

Use the bundled voice for reproductions. Exclude credentials, environment
files, cache files, private recordings, prompts and raw debug traces from
issues and artifacts. The key generation option prints the key to stderr.
Review logs before sharing them.

## Reporting an issue

Use a private maintainer channel or the repository's private vulnerability
report form if enabled. If neither is available, request a private contact
without posting sensitive details. Include the affected commit, platform,
redacted configuration and observed impact. No public response deadline or
supported-version policy has been established.
