# Overview of ov_vocs_db

ov_vocs_db is some inmemory db for a structured scheme of JSON items. The sctructure is realated to the management of vocs specific items like domains, projects, roles, loops and user entries. It implementes some ROLE BASED ACCESS CONTROL (RBAC) environment integrated with some domain and project structure management.

A domain may contain a set of user, role and loop entries, as well as a set of
projects, which each may contain some own set of user, role and loop entries.
An example scheme structure is defined as follows:

```json
{
	"domain_id" :
	{
		"id": "domain_id",
		"users" : {},
		"roles" : {},
		"loops" : {},
		"projects":
		{
			"project_id" :
			{
				"id" : "project_id",
				"users" : {},
				"roles" : {},
				"loops" : {}
			}
		}
	}
}
```
The scheme uses predefined keywords, which are **users**, **roles**, **loops**, **projects** as well as **id**.


Within ov_vocs_db 5 different entity types are managed, each entity type must contain unique IDs. Different entity types may use same ID e.g. a role may use the ID flightdirector@domain1 and some loop may use the same ID.

1. user
2. role
3. loop
4. project
5. domain

## Components of the database

The database contains of 3 main components:

1. ov_vocs_db - the inmemory database
2. ov_vocs_db_persistance - the persistance layer of the database
3. ov_vocs_db_api - the events to read and change the database

Each of the 3 components implements a different set of functions required for overall functionalitiy of the RBAC DB.

### ov_vocs_db

Main component of the DB is ov_vocs_db, which contains the inmemory storage of data. All functionalities required to populate and request VOCS related RBAC information are implemented here. In addition to the RBAC related dataset actual selected states may be stored for loops and will be reapplied at login.
This component is implemented to be used directly by some VOCS implementation and provide all access control and manage all access selected states for some VOCS system. This component is the core of some VOCS in terms of access control and access selection.

### ov_vocs_db_persistance

As persistance component a SNAPSHOT based storage system is used. All data of ov_vocs_db may be persistant within the filesystem and reloaded from the filesystem.
Snapshots are configurable with timeframe of a 1 sec resolution. Maximum performance of the persistance functionality is storing the DB every second. As changes within the authentication layer and state layer may vary both timespans are configurable independently. It is expected to use the state_snapshot functionaltiy, but to persist authentication data on request during change of the datasets.

### ov_vocs_db_api

This component implements the remote API used for RBAC control and management.
It interacts with the inmemory database as well as the persistance layer. There is no event to store or reload the dataset: each change is saved at once, except the ones of `db_set_layout` and `db_set_keyset_layout`, which are saved with the next change or snapshot. A change which is done, but could not be written to the disk, is answered without an error, the response has `"errors" : { "db" : "<reason>" }` then.

Within the remote API functions to get, create, delete and update data is implemented. Data is clustered in ov_vocs_db_entity types, which are:

1. domain
2. project
3. loop
4. role
5. user

All of these objects may be managed on a CRUD (create/read/update/delete) basis.
In addition subitems of the entities may be managed CRUD based, with access over its key.

#### Implementation overview

1. any (sub) object must be created before content may be set
2. any update keeps the keys which are not part of it, and replaces the value of each key given (see [UPDATE](#update))
3. to delete some (sub) key use the provided delete functionality
4. administration is level in project access and domain access

#### Service API

The events are provided by ov_core (ov_cc) at its websocket, ov_vocs provides
the ones which read data and those of the user itself. See include/ov_vocs_db_api.h
for who provides which kind of event, and the table at the end of
src/ov_vocs_db_api.c for all events and their kind.

The events which read data, and those of the user itself (`db_get_user_data` and
`db_set_user_data`, at ov_vocs only), are described in
[docs/api.md](../../../docs/api.md#data-of-the-db). The ones which change data are
described below: [CREATE](#create), [UPDATE](#update), [DELETE](#delete),
[UPDATE KEY](#update-key), [DELETE KEY](#delete-key) and [OTHER CHANGES](#other-changes).

#### Login

Login to the system as some user, project admin or domain admin.

##### request
```json
{
	"event":"login",
	"parameter":
	{
		"password":"user11",
		"user":"user11"
	},
	"uuid":"1-2-3-4"
}
```

##### response
```json
{
	"event":"login",
	"request":
	{
		"event":"login",
		"parameter":
		{
			"user":"user11"
		},
		"uuid":"1-2-3-4"
	},
	"response":
	{
		"mfa_required":true,
		"mfa":
		{
			"challenge":"<challenge>",
			"rpId":"<domain>",
			"allowCredentials":[]
		}
	},
	"uuid":"1-2-3-4"
}
```

ov_cc always requires the second factor, which has to follow. `mfa` is missing if the user has no authenticator yet. Without a second factor (ov_vocs, if not configured) the response is `{ "session" : "<session id>" }`. See [docs/api.md](../../../docs/api.md#session) for both.

#### Logout

Logout from the system.

##### request
```json
{
	"event":"logout",
	"uuid":"1-2-3-4"
}
```

#### CREATE

Create some new object. Each object MUST be created in some scope, which is either a domain or some project. For example a user object may be set as domain user or project user. Scope of a project MUST be domain. Projects are managed under domains only.

**NOTE** A new domain is created with some existing domain as scope, which the user has to be admin of. The user becomes the admin of the new domain. ov_cc allows it to its own admins (`admins` of its configuration) only. The first domain MUST be created externally within the filesystem before loading the data.

##### request
```json
{
	"event" : "db_create",
	"parameter" :
	{
	    "type"  : "<domain | project | user | role | loop>",
	    "id"    : "<id to create>",
	    "scope" :
	    {
	        "type": "<domain | project>",
	        "id" : "<parent scope id>"
	    }
	}
}
```

##### response
```json
{
	"event":"db_create",
	"request":
	{
		"event":"db_create",
		"parameter":
		{
			"id":"user14",
			"scope":
			{
				"id":"project1",
				"type":"project"
			},
			"type":"user"
		},
		"uuid":"1-2-3-4"
	},
	"response":{},
	"uuid":"1-2-3-4"
}
```

#### GET

Get some entire entity object from the database. The result will contain the whole entity object including all subobjects.

##### request
```json
{
	"event" : "db_get",
	"parameter" :
	{
		"type" : "<domain | project | user | role | loop>",
		"id" : "<id to get>"
	},
	"uuid":"1-2-3-4"
}
```

##### response
```json
{
	"event":"db_get",
	"request":
	{
		"event":"db_get",
		"parameter":
		{
			"id":"loop11",
			"type":"loop"
		},
		"uuid":"1-2-3-4"
	},
	"response":
	{
		"data":
		{
			"id":"loop11",
			"roles":
			{
				"role11":true,
				"role12":true,
				"role13":true,
				"role21":false,
				"role31":false
			}
		},
		"type":"loop"
	},
	"uuid":"1-2-3-4"
}
```

#### UPDATE

Update some entity with the content provided. Keys of the entity which are not part of `data` stay as they are, the value of each key given replaces the one stored:

| entity | key | what is replaced |
|---|---|---|
| domain, project | `users` | Users missing in it are deleted, except the user `admin`. Of a user who is there already the keys given are replaced, the others are kept. New users are added, without a password. |
| domain, project | `roles`, `loops` | All of them: roles or loops missing in it are deleted, and of each one the keys which are not given. |
| domain | `projects` | All of them, as `roles`: projects missing in it are deleted with their users, roles and loops. |
| any | any other | The value as a whole, e.g. `users` of a role. |

Never changed with it are:

- `id`: it has to be the one of the entity, if given
- `password`: refused for a user, role or loop, ignored within `users` and `projects` (the passwords stored are kept, with `projects` those of users who stay in their project), see `db_update_password`
- `ldap` of a user and `ldap_users` of a role: set by the import from LDAP only

If the data is refused nothing is changed, and the response may tell why: `{ "errors" : { "<id or key>" : "<reason>" } }`. `db_verify` has the same parameter, and tells whether the data is valid without a change.

##### request
```json
{
	"event" : "db_update",
	"parameter" :
	{
	    "type"  : "<domain | project | user | role | loop>",
	    "id"    : "<id to update>",
	    "data"  : { "<data to update>" }
	}
}
```

##### response
```json
{
	"event":"db_update",
	"request":
	{
		"event":"db_update",
		"parameter":
		{
			"data":
			{
				"name":"loop11"
			},
			"id":"loop11",
			"type":"loop"
		},
		"uuid":"1-2-3-4"
	},
	"response":{},
	"uuid":"1-2-3-4"
}
```

#### DELETE

Delete some entity from the DB.

##### request
```json
{
    "event" : "db_delete",
    "parameter" :
    {
        "type"  : "<domain | project | user | role | loop>",
        "id"    : "<id to delete>"
    }
}
```

##### response
```json
{
	"event":"db_delete",
	"request":
	{
		"event":"db_delete",
		"parameter":
		{
			"id":"user13",
			"type":"user"
		},
		"uuid":"1-2-3-4"
	},
	"response":{},
	"uuid":"1-2-3-4"
}
```

#### GET KEY

Get some key of some entity e.g. the users of some project.

##### request
```json
{
    "event" : "db_get_key",
    "parameter" :
    {
        "type"     : "<domain | project | user | role | loop>",
        "id" : "<id to get>",
        "key" : "<key to get>"
    }
}
```
##### response
```json
{
	"event":"db_get_key",
	"request":
	{
		"event":"db_get_key",
		"parameter":
		{
			"id":"loop11",
			"key":"id",
			"type":"loop"
		},
		"uuid":"1-2-3-4"
	},
	"response":
	{
		"id":"loop11",
		"key":"id",
		"result":"loop11",
		"type":"loop"
	},
	"uuid":"1-2-3-4"
}
```

#### UPDATE KEY

Update some key of some entity with some data. E.g. update the users object of some role. The value is replaced as with [UPDATE](#update). The keys `id` and `password`, `ldap` of a user and `ldap_users` of a role are refused.

##### request
```json
{
    "event" : "db_update_key",
    "parameter" :
    {
        "type"  : "<domain | project | user | role | loop>",
        "id"    : "<id to update>",
        "key"   : "<key to update>",
        "data"  : { "<data to update>" }
    }
}
```

##### response
```json
{
	"event":"db_update_key",
	"request":
	{
		"event":"db_update_key",
		"parameter":
		{
			"data":null,
			"id":"loop11",
			"key":"x",
			"type":"loop"
		},
		"uuid":"1-2-3-4"
	},
	"response":{},
	"uuid":"1-2-3-4"
}
```

#### DELETE KEY

Delete some key of some entity. The keys refused are the ones of [UPDATE KEY](#update-key).

##### request
```json
{
    "event" : "db_delete_key",
    "parameter" :
    {
        "type"  : "<domain | project | user | role | loop>",
        "id"    : "<id to update>",
        "key"   : "<key to delete>"
    }
}
```

##### response
```json
{
	"event":"db_delete_key",
	"request":
	{
		"event":"db_delete_key",
		"parameter":
		{
			"id":"loop12",
			"key":"roles",
			"type":"loop"
		},
		"uuid":"1-2-3-4"
	},
	"response":{},
	"uuid":"1-2-3-4"
}
```

#### OTHER CHANGES

Provided by ov_cc only, as all events which change data. The response is empty, or has `errors`.

| event | parameter | who | |
|---|---|---|---|
| `db_set_layout` | `role`, `layout` | admins of its project or domain | layout of the role |
| `db_set_keyset_layout` | `domain`, `name`, `layout` | admins of the domain | layout `name` of the domain |
| `db_add_domain_admin` | `domain`, `user` | admins of the domain | the user has to be one of the domain or its projects |
| `db_add_project_admin` | `project`, `user` | admins of the project | the user has to be one of the project or its domain |
| `db_update_password` | `user`, `password`, `current_password` | the user itself, and its admins | `current_password` is required for the own password only. 5005 if the users are the ones of LDAP |
| `db_ldap_import` | `domain` | admins of the domain | imports from LDAP, only to the domain of the LDAP configuration (else 5000). 1003 if LDAP is not configured |

#### ADMIN DOMAINS

Get a list of the domains the currently logged in user is admin of.

##### request
```json
{
    "event" : "db_get_admin_domains"
}
```

##### response
```json
{
	"event":"db_get_admin_domains",
	"request": { "event":"db_get_admin_domains", "uuid":"1-2-3-4" },
	"response": { "domains": [ "localhost" ] },
	"uuid":"1-2-3-4"
}
```

#### ADMIN PROJECTS

Get a list of the projects the currently logged in user is admin of.

##### request
```json
{
    "event" : "db_get_admin_projects"
}
```
##### response
```json
{
	"event": "db_get_admin_projects",
	"request": {
	"event": "db_get_admin_projects",
    "uuid": "d49f6f4a-ce6f-6aee-83b6-547f55b758b1"
  },
  "response": {
    "projects": {
      "project@localhost": {
        "domain": "localhost",
        "id": "project@localhost",
        "name": null
      }
    }
  },
  "uuid": "d49f6f4a-ce6f-6aee-83b6-547f55b758b1"
}
```
