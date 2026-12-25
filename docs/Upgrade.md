# Updates

Before an update make a backup ([Installation.md](Installation.md), section 11).

## From 4.7.0

Install the new packages ([Installation.md](Installation.md), section 10). The
configurations of 4.7.0 work unchanged, but for the three cases below. The services are
to be restarted: `openvocs.target`, and `ov_cc_interconnect.target` on a host where the
interconnect is installed, which is no part of the first one. Going back works as
well. What a later release refuses is added here, with the command which finds it.

**`multicast/interface` on a host with ov_cc_ice_proxy:** 4.7.0 did not read this key
in the ICE proxy. Now who talks is sent to the loops on this interface. If the
file was copied from another host and has the address of that one, nobody is heard.
Compare the address with the ones of the host:

```
grep -A1 '^multicast:' /etc/openvocs/config.yaml
ip -4 -brief address
```

**`backend/mixer` of the configuration of the vocs with `noise` above 0 dB, or an `agc`
out of its limits:** the mixers refused it with 4.7.0 as well, and came again without
end: there was no audio. Now ov_cc_vocs refuses the configuration as well,
the log tells `backend config with a noise of the mixers above 0 dB` or
`backend config with an invalid agc of the mixers`. The interconnect does the same for
`noise` of its own mixers (`config of the mixers with a noise above 0 dB`). Correct the value at the web page
of ov_cc ([configuration.md](configuration.md)).

**`webauthn/require_user_verification` with `mfa` in the configuration of the vocs:**
4.7.0 did not read this key there. Now the login of voice clients needs the PIN or
the biometrics of the authenticator: users whose authenticator has none are refused.
Set it to `false`, or remove it, for a login as before.

What is different without anything to be done:

- Interconnect: the default of `limits/keepalive (sec)` is 30 instead of 300, a peer is
  given up after 4 instead of 5 which are not answered: a lost connection is noticed
  after about 150 s, not 25 minutes. A value in the configuration is kept: the example of
  4.7.0 had `"keepalive (sec)": 300`. Whoever copied it removes the key, or sets 30.
- Modules built for 4.7 have to be installed again, built for 4.8: they look for
  libraries `libov_*.so.4`, the ones of 4.8 are `libov_*.so.4.8`
  ([Installation.md](Installation.md), "Packages of modules").

## From 4.6 or older

**Configurations of 4.6 and older are not supported any more: they may be refused, or
do something else than before.** Whoever comes from there configures openvocs
anew. The data can be taken along:

| Data | Where | Taken along |
|---|---|---|
| Users, roles, loops, passwords (DB of ov_cc) | `/var/lib/openvocs/ov_cc/db`, up to 4.5.7 `/etc/openvocs/ov_cc` | yes: it is kept, or moved by the package `openvocs-cc` |
| Certificates of the web servers, passwords of the services | `/etc/openvocs/certificate`, `/etc/openvocs/services` | yes, they are kept |
| Log store and its key | `/var/log/openvocs/messages`, `/var/lib/openvocs/ov_cc/log.key` | yes: `ov_cc_log` reads it |
| Recordings | the directory the recorder is configured with | yes: enter the same directory and the same password in its new configuration. Recordings of 4.6.9 and later which are encrypted cannot be read by 4.6.8 and earlier |
| `config.json`, `config.yaml`, web domains, config store of ov_cc | see below | **no**, they are created anew. Copy single values by hand, with the names of [configuration.md](configuration.md) |

On each host, after the backup:

1. Stop the services and install the new packages. The package of ov_cc moves the DB
   of 4.5.7 and before, for which it needs the former configuration: do not
   remove it before this step.

   ```
   sudo systemctl stop openvocs.target
   sudo systemctl stop ov_cc_interconnect.target    # only where it is installed
   sudo apt install ./openvocs*_<version>-<release>_*.deb      # Debian, Ubuntu
   sudo zypper install ./openvocs*-<version>-<release>.*.rpm   # openSUSE Leap
   ```

2. Put the former configuration aside, all of it which the host has:

   ```
   sudo mkdir -m 0700 /root/openvocs-former
   for f in etc/openvocs/config.yaml etc/openvocs/ov_cc/config.json \
       etc/openvocs/ov_cc/domains/domain.json \
       etc/openvocs/ov_cc_vocs/domains/domain.json \
       var/lib/openvocs/ov_cc/config_store.json; do
       if sudo test -e /$f; then
           sudo mv /$f /root/openvocs-former/$(echo $f | tr / _)
       fi
   done
   ```

3. Create the new one, and start:

   ```
   sudo /etc/openvocs/ov_config.sh <name of the server>
   sudo systemctl start openvocs.target
   sudo systemctl start ov_cc_interconnect.target    # only where it is installed
   ```

4. Log in at the web page of ov_cc with the same password as before, and enter what
   was different from the defaults: the configurations of the services, modules (SIP,
   recorder ...). If nobody is an admin there: `control/admins` of
   `/etc/openvocs/ov_cc/config.json` names the admins, by default `admin`.

If it does not work, restore the backup with the former packages
([Installation.md](Installation.md), section 11).
