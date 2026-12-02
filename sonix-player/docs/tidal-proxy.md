# Tidal through a verified HTTPS proxy

The player supports an HTTPS CONNECT proxy specifically for Tidal. Its OAuth,
API, audio files, DASH initialization/media segments and list/track covers use
the same route, including redirects to other CDN hosts. Other services retain
their existing routing. This requires neither a VPN on the player nor an extra
powered device at home.

Settings in `/usr/data/device_config.ini`:

```ini
[tidal]
proxy_url = https://proxy.example.org:9445
proxy_username = your-user
proxy_password = your-password
```

No proxy is enabled by default. An empty `proxy_url` uses direct networking.
Once configured, a malformed/unavailable proxy or failed authentication stops
the request with an error; it never retries directly. Only HTTPS proxy URLs
without embedded credentials, a path prefix, query or fragment are accepted.
The origin must also use HTTPS. Credentials go only to the proxy, inside TLS.
The proxy resolves origin DNS; the player resolves only the proxy hostname.

TLS to the proxy and TLS to the original Tidal/CDN host both verify their
certificate chains and hostnames against the configured CA bundle. A built-in
OpenSSL SSL BIO carries the inner TLS connection through the outer one;
connection ownership closes both without an additional helper process.
CONNECT responses have bounded headers and a total read deadline.

The proxy configuration does not supply Tidal application keys, a Tidal login
or a subscription. Existing streaming keys and a valid account remain required.
In particular, a build without `streaming-keys.key` cannot open a sealed key
file from a build using another key. Preserve the existing build key when
making firmware, or configure the user's own compatible `keys_file`.

## Deployment in this workspace

All infrastructure and personalized settings are declared in
`/home/gidrex/Projects/jura-vpn/infra`:

- `ansible/roles/sonix-tidal-proxy`: isolated server service.
- `ansible/playbook-sonix-tidal-client.yml`: generates a private settings
  fragment in ignored `artifacts/sonix-tidal-proxy.ini`. With an explicit
  `sonix_tidal_client_config_path`, it updates only these three keys in an
  existing `device_config.ini`, preserving the other settings.
- `docs/tidal-proxy-plan.md`: deployment state, checks and remaining device work.

No proxy password or personal Tidal session belongs in this repository or a
shared firmware image. The local binary artifact is not automatically installed
on a connected player. Device access and compatible streaming keys are needed
before installing it and checking real playback.

## Verification

`make test-network` builds the real HTTP/TLS code into a small CLI and runs a
local TLS proxy/origin fixture. It checks concurrent TLS initialization,
complete binary GET and streaming bodies, fragmented CONNECT responses,
cross-host redirects with preserved signed queries, credential isolation,
wrong/missing auth, oversized and stalled headers, both hostname checks,
untrusted certificates, truncated bodies, cancellation, direct routing for
unrelated services and no direct retry after proxy failure.

`make test` includes these checks. The fixture accepts `--runner` to run a MIPS
probe under QEMU against the shipped OpenSSL 1.1 libraries. The host probe can
also be built with AddressSanitizer/UndefinedBehaviorSanitizer. These tests do
not measure physical-player RAM/battery use or prove Tidal account playback.
