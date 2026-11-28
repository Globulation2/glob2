# Security policy

Report security problems privately, not in public issues, so they can be fixed
before anyone can use them against players.

## Report a vulnerability

Use GitHub's private reporting:
[open a security advisory](https://github.com/Globulation2/glob2/security/advisories/new).
Only you and the maintainers can see it. Include:

- what an attacker can do, and what they need first (a crafted map, save or
  replay, a malicious room or relay message, an account on the online service);
- the affected version, platform and edition (desktop, mobile, browser or the
  online service), or the commit for a source build;
- steps or a minimal file that reproduces it.

A maintainer replies in the advisory, works on the fix there with you, and
can credit you in the advisory once it is published.
Please don't test against other players' accounts or data, and don't run load
or denial-of-service tests against `app.glob2.online`.

## Supported versions

Fixes go into the next release. Supported are the
[latest release](https://github.com/Globulation2/glob2/releases/latest), the
store and browser builds made from it, and the online service at
`app.glob2.online`. Older releases are not patched.

## Scope

In scope:

- the game clients, including loading maps, saves, replays and scripts from
  untrusted sources ([how the loaders defend themselves](docs/development/untrusted-inputs.md));
- multiplayer: the turn protocol, the match relay and LAN play;
- the online platform in `services/online/`: accounts, rooms, ratings and its API;
- crash and problem reports sent from the game.

The desktop [MCP server](docs/development/mcp-ui-server.md) is off by default
and, when enabled, deliberately lets any local program on `127.0.0.1` view and
operate the game window. That local access is by design. A way to reach it from
another machine or from a web page is a vulnerability.

For bugs that are not security problems, see [Support](SUPPORT.md).
