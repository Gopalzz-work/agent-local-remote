# Own TLS service instead of SSH

The Target Tool is a service that listens on one port of the Target, and the Broker keeps one TLS 1.3 connection open to each Target. The first design used SSH. We replaced it because the project must work without other software on the Target, and post-quantum encryption is required on all Targets. All encryption comes from OpenSSL 3.5 LTS, linked statically and built without the parts that we do not use. The project has no encryption of its own.

## Considered Options

- **SSH server of the Target**: rejected. The SSH server in Windows (OpenSSH 9.5) has no post-quantum key exchange, and the newer Microsoft releases are previews. An offline Windows PC needs an installer. The Tools Password needs a special account and changes to the SSH server settings.
- **AWS-LC**: the second choice. Its TLS part is C++, so the build would need a C++ compiler.
- **BoringSSL**: rejected. Its password mode replaces the post-quantum key exchange, and it gives no API stability.
- **wolfSSL**: rejected because of its GPLv3 license.
- **Mbed TLS 4.3**: rejected. It has no post-quantum key exchange.
- **libsodium**: rejected. It has no TLS, so we would have to design a protocol.
- **One new connection for each command**: rejected because of the connection time.

## Consequences

- The service has full rights and is always on. A defect in the login code can give an attacker full control of the Target. The login code needs its own review and fuzz tests.
- The Target Tool contains two third-party libraries, OpenSSL and LZ4 (v1.12.0 or later, block functions only). No other library is permitted there. They do not follow the Power of 10 rules, and OpenSSL uses the heap internally.
- LZ4 compresses a packet before encryption, only when the result is smaller. Login packets are never compressed. The size of a compressed packet can give a hint about its content.
- Only one version of the Target Tool runs on a Target. The newest version stays, and it supports older Controllers.
- A security fix in the TLS library that affects us needs a new release of this project.
- A connection without post-quantum key exchange is refused, with no exception.
- The first installation uses the Setup Kit, or an existing SSH login on Linux. After that, nothing uses SSH.
- The speed is not measured yet. The person decided to measure it as the last step.
