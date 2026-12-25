# Coordinated Vulnerability Disclosure Policy — openvocs community (core)

Spacecomms GmbH maintains openvocs, a voice communication system used in
operations where availability and confidentiality matter. We welcome reports
of vulnerabilities and work with the people who report them to fix the issue
before it becomes public.

This policy applies to the repository `community`. The same policy applies to all
repositories of openvocs (community and the modules); only the scope section
differs. For how the security of this repository works, see
[SECURITY.md](SECURITY.md).

## Scope

In scope: the core of openvocs: ov_cc, ov_cc_vocs, ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_merge, ov_cc_interconnect, the libraries below src/lib, the web clients below src/HTML and the packaging below resources.

openvocs community is open source (Apache License 2.0). Please do not report vulnerabilities in public issues, merge requests or forums: use the contact below.

Out of scope:

- vulnerabilities of third-party software openvocs depends on (OpenSSL, libsrtp, Opus, the operating system, browsers ...): report them to their maintainers. Tell us as well if openvocs uses them in a way that makes the vulnerability exploitable
- configurations that the documentation marks as insecure or as for test only
- denial of service by volume alone (flooding a port), unless a small amount of traffic causes a disproportionate effect
- findings of automated scanners without a demonstrated impact
- social engineering, physical attacks, and attacks on the infrastructure of Spacecomms GmbH (web sites, mail, GitLab) — these are not covered by this policy

If you are unsure whether something is in scope, report it anyway.

## How to report

Send your report to **Spacecomms GmbH, security@spacecomms.com**, subject
starting with `[SECURITY]`.

Please include:

- the affected repository, component and version (package version, or git
  commit and branch)
- a description of the vulnerability and its impact
- steps to reproduce, a proof of concept or a test case, and the configuration
  needed
- whether the issue is already known to others or exploited
- how you want to be credited, or that you want to stay anonymous

Do not put vulnerability details into public issues, merge requests, chats or
mailing lists. If you need an encrypted channel, ask for one in a first mail
without details.

## What you can expect from us

| Step | Target |
|---|---|
| Confirmation that we received your report | within 5 business days |
| First assessment (accepted, need more information, or not a vulnerability), with a severity based on CVSS v4.0 | within 10 business days |
| Fix available, critical severity | within 30 days after the assessment |
| Fix available, high severity | within 60 days after the assessment |
| Fix available, medium or low severity | within 90 days, or the next release |
| Status updates while we work on it | at least every 30 days |

These are targets, not guarantees. If we cannot meet one, we tell you why and
agree a new date with you.

For confirmed vulnerabilities we:

- fix the supported versions (see below) and publish the fix in a release
- publish a security advisory with a description, affected and fixed versions,
  severity and mitigations
- request a CVE identifier where appropriate
- credit you in the advisory, unless you prefer not to be named

## Disclosure

We ask you to keep the vulnerability confidential until a fix is released or
**90 days** after your report, whichever comes first. We may agree a different
date with you, for example when a fix needs longer or when the issue is
already being exploited. We publish the advisory together with the fix and let
you know beforehand. After that you are free to publish your own findings.

## Supported versions

Security fixes are made for:

- the branch `development`
- active LTS release lines (24 months of bugfix and security support on
  `support/<major>.<minor>`) and the latest standard minor release
- older releases under commercial Extended LTS agreements with Spacecomms GmbH

For the current list of supported release lines and end-of-support dates, see
[SUPPORT.md](../SUPPORT.md) and [RELEASE_POLICY.md](../RELEASE_POLICY.md).
Please check that the issue still exists on a supported release before you
report it, where you can.

## Safe harbour

We will not take legal action against you, and will not ask others to, for
research that follows this policy in good faith. Good faith means that you:

- test only against systems you own or are explicitly allowed to test, and
  never against operational systems of our customers
- do no more than needed to show the vulnerability: do not access, change or
  delete data of others, do not keep data you came across, and do not degrade
  the availability of a system
- do not use social engineering, physical attacks or denial of service
- give us a reasonable time to fix the issue before you disclose it, as
  described above
- do not demand payment in exchange for the details of a vulnerability

If a third party takes legal action against you for research that follows
this policy, we will make it known that your actions were authorised by this
policy. We do not run a bug bounty programme.

## Changes to this policy

This policy may change. The version in the branch `development` of each
repository applies.
