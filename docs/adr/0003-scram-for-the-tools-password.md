# SCRAM for the Tools Password

Anyone who knows the Tools Password can connect a new Controller, and that gives full control of the Target. The Target checks it with SCRAM-SHA-256, tied to the TLS connection with `tls-exporter` (RFC 9266). The password never goes over the network, and each side proves that it knows it. A false Target is therefore detected, and the person does not compare key fingerprints. After this step, the Controller connects with its own key.

## Considered Options

- **Send the password inside TLS**: rejected. The first connection goes to an unknown Target, so a false Target could read the password.
- **A PAKE such as SPAKE2+ or OPAQUE**: rejected. It would prevent offline guesses, but OpenSSL does not have one, and the BoringSSL one is not post-quantum.

## Consequences

- A false Target can try to guess the password offline. The minimum length is 12 characters.
- After 5 wrong passwords, the Target refuses new Controllers for 1 minute, and longer each time.
- A new Tools Password does not remove the Controllers that already have access.
