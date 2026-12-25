# ov_ldap_user_import

Writes the users of an LDAP directory to the domain file of a domain
(`path`, `domain` and `ldap` of its config, see `config/default_config.json`).

## Reserved names

A uid of the directory with the name of a user of the config of ov_cc is
never written as a user of LDAP (its owner logged in with LDAP and the rights
of that user). The names are:

- `control/admins`, `control/daemon_users` and `control/vocs_users` of this
  config (with the defaults of ov_core: `ov_services`, `ov_vocs`),
- `reserved_users` of this config,
- with `"cc_config" : "/etc/openvocs/ov_cc/config.json"` (the path of the
  config of ov_cc): `control/admins`, `daemon_users` and `vocs_users` of that
  config as well. A path which cannot be loaded fails the import. The default
  config has `null` (not set), as there may be no ov_cc at the host of the
  import: set the path wherever there is one.

Without `cc_config` the lists of this config have to be the ones of ov_cc.
ov_cc itself drops users of LDAP with one of its names when it loads the
domain file (`ov_vocs_db_set_ldap_reserved_users`).

## Ids the DB refuses

ov_cc loads all of its DB or, with one id it refuses, nothing: it does not
start (the log tells the id and its domain). Such ids are left out, with an
error in the log, and the others are imported:

- a uid which is no id of the DB: empty, more than 255 bytes, starting with
  `.`, `config.json`, or with `/`, `\` or control characters (`host/a`),
- if `path` is the file of a domain in the DB of ov_cc
  (`<db/path>/auth/<domain>/config.json`): a uid which is a user of another
  domain or of a project. Nothing is imported if another file of the DB cannot
  be read, or if the uid is also a local user of the domain.

With any other `path` the users of other domains are not known. Whoever copies
the file to the DB has to see to it that no uid is in two domains.

ov_ldap_role_import does the same with the ids of roles, and leaves out members
which are users of another domain only.

ov_cc must not run while a file of its DB is written: it reads the file at its
start only, and replaces it with its next save.
