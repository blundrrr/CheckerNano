# Checker Nano 7 — The Challenge

[Back to the project README](README.md)

## The challenge — How secure can we make an iPod nano 7?

I would like to issue an open challenge to the community: **how far can we push the security of an iPod nano released in 2012?**

Checker Nano 7 already demonstrates that this hardware can sign Solana transactions locally. The next challenge is to make that process as secure, reliable and verifiable as the hardware and its homebrew environment allow. I invite embedded developers, cryptographers, security researchers, reverse engineers and iPod enthusiasts to question the current implementation, identify its weaknesses and help build a stronger one.

In particular, I would love to see contributions that:

- Evaluate the quality of on-device entropy and strengthen cryptographic key generation.
- Reduce the USB debug attack surface and investigate more isolated communication mechanisms.
- Improve private key protection, PIN security and the handling of sensitive data in memory and persistent storage.
- Strengthen transaction parsing and on-device verification so that users can make informed signing decisions, even when the host is untrusted.
- Develop reproducible security tests, document realistic threat models and investigate the security capabilities and limitations of the original hardware.

Every improvement should be backed by evidence, not assumptions. Discovering a hardware limitation is just as valuable as finding a way to overcome it.

Please perform security research only on devices and test environments you own or are authorized to assess, using test-only keys and no valuable funds. Share non-sensitive findings and improvements through [GitHub Issues](../../issues) and [Pull Requests](../../pulls), or join the [Checker development community](https://t.me/checkerdevs). Report potentially exploitable vulnerabilities privately using the [maintainer’s contact details](README.md#author-and-contact) so they can be addressed before public disclosure.

This challenge does not change the test-only status of Lite Beta v0.1.0. The aim is not to claim that the iPod can match a purpose-built hardware wallet, but to discover how far open-source engineering and collective research can improve its security within its actual constraints.

**Let's find out, together, how secure a 2012 iPod nano can become.**

## Join the Checker community — building what comes next

Checker Nano 7 is a research experiment, but the vision behind Checker extends beyond the iPod. I would like to bring together a community of people interested in building an independent, open-source hardware wallet designed from the ground up for self-custody.

If you believe in decentralization, clean and thoughtful design, security, privacy and the freedom to control your own funds, you are in the right place. I welcome anyone who shares these values and wants to help shape the future of Checker.

The ambition is to explore the development of a dedicated Checker hardware device, with open-source firmware, transparent security architecture and an independently verifiable user experience. Any future production device would require dedicated engineering, thorough security review and extensive testing. Checker Nano 7 is an experimental starting point for that journey, not a production-ready device or a promise of a commercial launch.

Whether you are an embedded systems engineer, a blockchain developer, a cryptographer, a security researcher, a hardware or industrial designer, a UX/UI designer, or simply someone passionate about self-custody, there is room for you to contribute. You do not need to own an iPod to take part in the wider Checker project.

There are two ways to get involved:

- **Contribute to Checker Nano 7:** open an [issue](../../issues), submit a [pull request](../../pulls), share reproducible test results, propose improvements or help review the implementation and documentation.
- **Join the wider Checker development community:** connect with other builders, discuss ideas, explore hardware and software architectures, and help shape a potential future open-source Checker device.

### Join the Checker team

**[Checker Developers — Telegram community](https://t.me/checkerdevs)**

**[Checker — Official X account (@checkerwallet)](https://x.com/checkerwallet)**

This community is an open invitation to collaborate, learn and build together. The goal is to create something that people can understand, inspect, independently verify and ultimately trust on the strength of its engineering, rather than on promises alone.

Let's build an open future for self-custody, together.
