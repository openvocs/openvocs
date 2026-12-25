<!--
SPDX-FileCopyrightText: 2025 German Aerospace Center (DLR)
SPDX-License-Identifier: Apache-2.0
-->
<div style="text-align: center;">
<img src="images/ov_black.png" alt="OPENVOCS logo" />

# **O P E N V O C S ®**
## User Guide 2.0 - for web client 4.8 - Last Update 2026-12-25
</div>

---
## Table of Content
* [1. Introduction](#1-introduction)
* [2. OPENVOCS®](#2-openvocs)
* [3. Voice Client](#3-voice-client)
    * [3.1 Login and role selection](#31-login-and-role-selection)
    * [3.2 The loop page](#32-the-loop-page)
    * [3.3 Voice loop tiles](#33-voice-loop-tiles)
    * [3.4 Monitoring and talking](#34-monitoring-and-talking)
    * [3.5 Volume](#35-volume)
    * [3.6 Pages](#36-pages)
    * [3.7 Menu](#37-menu)
    * [3.8 Settings](#38-settings)
    * [3.9 What is remembered](#39-what-is-remembered)
    * [3.10 Connection loss](#310-connection-loss)
    * [3.11 Phone calls](#311-phone-calls)
    * [3.12 Merged loops](#312-merged-loops)
* [4. Administration](#4-administration)
    * [4.1 Login](#41-login)
    * [4.2 Services](#42-services)
    * [4.3 Users, roles and loops](#43-users-roles-and-loops)
    * [4.4 Saving](#44-saving)
    * [4.5 LDAP](#45-ldap)
    * [4.6 Log messages](#46-log-messages)
    * [4.7 Modules](#47-modules)
    * [4.8 Recordings](#48-recordings)
    * [4.9 Overview](#49-overview)
* [5. Client configuration](#5-client-configuration)
* [6. Contributors](#6-contributors)
* [7. Contact](#7-contact)

> **About the screenshots:** the screenshots were taken with an earlier version
> of the clients. Layout and colours are the same, small details differ. Where a
> screenshot shows something that no longer exists, the text says so.

---
## 1. Introduction
Voice communication is a crucial part of conducting space missions. A voice
system that provides all necessary functionality is in high demand. For this
reason the German Aerospace Center (Deutsches Zentrum für Luft- und Raumfahrt -
DLR e.V.) started the project OPENVOCS® to develop a new dynamic voice
conferencing system.

---
## 2. OPENVOCS®
OPENVOCS® is a purely software-based voice communication system developed
within the department 'Space Operations and Astronaut Training', especially for
space mission operations.

- Voice communication is organised in **voice loops**: audio conferences that
  run in parallel. A user can listen to several loops at the same time.
- Access is **role based**. A user logs in, picks one of their roles, and the
  role decides which loops are available and whether the user may only
  *monitor* (listen) or also *talk* in each loop.
- Roles and loops belong to a **project** (for example a mission). Projects
  belong to a **domain**. Users, roles and loops can be defined for one project
  or for the whole domain.
- The system is a server-client system built on common internet technology. Both
  clients run in a standard web browser, nothing has to be installed.

There are two clients:

| Client | Address | Used for |
|---|---|---|
| Voice client | `https://<server>/app/vocs/` (`https://<server>/` forwards to it) | listening and talking in voice loops |
| Control page | `https://<control server>:1445/` | configuring the services, and setting up domains, projects, users, roles and loops of all servers |

**Browser:** Firefox is tested and recommended. Other browsers work as well but
may behave unexpectedly. Registering a USB PTT device ("Add HID", see
[3.8](#38-settings)) needs a browser with WebHID support.

---
## 3. Voice Client

### 3.1 Login and role selection

1. Open `https://<server>/app/vocs/`.
2. Enter username and password. The **LOGIN** button becomes active once both
   fields are filled. Click it or press Enter.
   - Press and hold the eye symbol in the password field to show the password.
   - The circle arrow button in the top-left corner reloads the page.
   - Below the form the server and the client version are shown, and the keyset if the
     address of the page names one (`?keysetname=...`).
   - Depending on the configuration an on-screen keyboard is shown.

<img src="images/01_Login.png" alt="Login page" width="40%"/>

   If the installation requires a second factor, the browser asks for your
   authenticator (Touch ID, Windows Hello or a security key) after the password. It is
   set up with the first login, if an administrator allowed it (**Reset**, see
   [4.1](#41-login)). Open the page with the name of the server, not its IP address:
   browsers refuse a second factor there.

3. Select a role by clicking on it. Only the roles assigned to the user are
   listed, without `admin`: this role is for the control page only. **LOGOUT** brings you back to the login form.

<img src="images/02_Role_Selection.png" alt="Role selection" width="40%"/>

4. The voice client starts and loads the loops and the layout of the role. Loops without
   a place in the layout are shown in the free cells of the first page.

When the voice client starts, the browser asks for permission to use the
microphone. Allow it. Without a microphone the client shows *"Please connect a
microphone to your device and reload the page!"*

Messages on the login page:

| Message | Meaning |
|---|---|
| *You have entered an invalid username or password.* | Login was refused. The password field is cleared, try again. After three failed logins in a row further ones are refused for up to 30 seconds, with the same message. It is also shown if a second factor is required, and no administrator allowed you to set up the first one. |
| *Connection to server lost. Please wait.* | The server cannot be reached. The client retries by itself. |
| *Error: ... (Code: 5006)* | Too many logins at the same time. Try again. |
| *Error: ... (Code: 5007)* | The password could not be checked, e.g. the LDAP server cannot be reached. |
| *Authorization failed.* | The selected role could not be activated. |

The role can be changed later in the [menu](#37-menu).

### 3.2 The loop page

After login the loops of the role are shown as tiles in a grid. All tiles are
grey: no loop is switched on and nothing is audible, even if there is voice
traffic. (Loops that were on at the last logout are switched on again, see
[3.9](#39-what-is-remembered).)

<img src="images/03_Loop_off.png" alt="Voice client with all loops off" width="70%"/>

The bar at the bottom contains, from left to right:

- the **OPENVOCS® logo**: opens and closes the [menu](#37-menu),
- a small **waveform** of the microphone signal,
- the **PTT button** (or a microphone toggle button, see
  [3.4](#34-monitoring-and-talking)),
- the **button with two arrows** for merged loops, if merging is switched on (see
  [3.12](#312-merged-loops)),
- the **page buttons** (see [3.6](#36-pages)).

### 3.3 Voice loop tiles

<img src="images/03_GUI_OFF_Kachel_new.png" alt="Voice loop tile" width="40%"/>

- **Name** of the loop in the middle of the tile. Long names are cut after 30
  characters.
- **Headphones / microphone symbols** show what the role is allowed to do:
  - headphones only: the loop can only be monitored,
  - headphones and microphone: talking is allowed as well.
- **Person symbol with number**: number of participants currently in the loop.
- **Line below the name**: names of the users who are talking right now.
- **Speaker symbol with slider** (bottom left): volume of this loop, see
  [3.5](#35-volume). The screenshots show a number and a telephone button there:
  the current client shows the slider instead, and has no telephone button.
- **OFF** (bottom right): switches this loop off.
- A loop can have a coloured bar (red, orange or yellow) at its name if the
  administrator marked it as highlighted.
- **Yellow line "merged with ..."**: the loop is merged with another one, see
  [3.12](#312-merged-loops).

### 3.4 Monitoring and talking

#### Switching a loop

Click on the upper part of a tile to step through the states:

| Click | Loop with talk permission | Loop with monitor permission only |
|---|---|---|
| 1st | off (grey) → **monitoring** (blue) | off (grey) → **monitoring** (blue) |
| 2nd | monitoring → **talking** (green) | monitoring → off (grey) |
| 3rd | talking → monitoring (blue) | |

- **OFF** switches the loop off from any state.
- Any number of loops can be monitored at the same time.
- Only one loop can be in talking state. If a second loop is switched to
  talking, the first one falls back to monitoring. (The system can be configured
  to allow talking in several loops at once.)
- A **white frame** around a tile means someone is talking in that loop: somebody
  opened the microphone, or the voice detection of the server noticed a voice. A tile
  which is off gets the frame from the voice detection only.

<img src="images/04_Loop_Talk.png" alt="Loops in monitoring (blue) and talking (green) state" width="70%"/>

#### Talking

To be heard in a loop, the tile must be green **and** the microphone must be
opened. How the microphone is opened depends on the mode:

- **PTT mode (push to talk):** the microphone is open only while the trigger is
  held. It is closed as well if the window loses the focus or is hidden meanwhile:
  press the trigger again then.
- **Toggle mode:** the first trigger opens the microphone, the next one closes
  it. The bar shows a microphone button instead of the PTT button.

Triggers:

| Trigger | Remark |
|---|---|
| PTT / microphone button in the bottom bar | mouse or touch |
| Space bar | not while typing in a form field |
| Mouse wheel click (middle mouse button) | |
| First button of a connected gamepad | |
| Registered USB HID device (e.g. headset PTT) | see [3.8](#38-settings) |
| Fullscreen PTT | whole screen acts as PTT button, see below |

Which mode and which triggers are active is set by the system configuration, see
[5](#5-client-configuration). In the [settings](#38-settings) the mode can be changed
(**lock PTT**) and a USB HID device added. Space bar, mouse wheel, fullscreen PTT and
secure voice PTT are switched on and off in the configuration only.

While the microphone is open:

1. the PTT button turns green,
2. the waveform in the bottom bar turns green and follows the microphone signal,
3. your name appears under the loop name in the talking loop, for you and for
   everybody else in the loop,
4. the tile gets a white frame.

<img src="images/05_active-waveform.png" alt="Talking with open microphone" width="70%"/>

**Fullscreen PTT:** if enabled, a *fullscreen PTT* checkbox is shown next to the
PTT button. When it is ticked, the whole screen becomes a PTT area: press and
hold anywhere to talk. Press ESC to leave fullscreen PTT.

**Microphone lost:** if the microphone is unplugged, or the browser may not use it
any more, the client takes the default one of the system. If there is none, a red
message above the bar tells that nobody hears you, and the PTT button does not turn
green. The message disappears once a microphone works again.

**Microphone with secure voice PTT:** for headsets with a hardware PTT that
switches the microphone itself. The client keeps the microphone open, the
on-screen buttons and the other triggers are disabled, and the talking
indication follows the audio signal. If this microphone is unplugged or missing, no
other one is taken, because no hardware would mute it: the red message stays until
the microphone is connected again, or you choose another one in the menu. Choose the
headset in the menu (audio settings) and do not leave it at "System default": the
system may change its default device by itself.

### 3.5 Volume

Each tile has its own volume slider next to the speaker symbol. It is always visible,
the screenshot shows an earlier one which opened above the symbol.

- Range 0 (silent) to 100 (maximum) in steps of 10, default 50.
- The speaker symbol changes with the level.
- The slider can only be used while the loop is switched on.

<img src="images/06_GUI_Vol_Slider_new.png" alt="Volume slider" width="40%"/>

### 3.6 Pages

The administrator may spread the loops of a role over several pages (the layout of the
role, see [4.3](#43-users-roles-and-loops)). Loops without a place in the layout are all
on the first page, whose tiles get smaller if there are many. The numbered page buttons
are in the lower-right corner.

- **Only the loops of the page currently shown are active.** When you change the
  page, loops that are not on the new page are switched off, and the loops of
  the new page return to the state they had when you last left it.
- A loop that the administrator placed on both pages keeps running.
- A page button is highlighted when someone talks in a loop on that page.

### 3.7 Menu

Click the OPENVOCS® logo in the lower-left corner to open the menu. Click it
again to close it.

<img src="images/07_menu-open.png" alt="Menu" width="70%"/>

- **User name** at the top.
- **Role:** all roles of the user, the current one is marked. Click another role
  to switch to it. The client reloads in the new role.
- **audio:** click it to open the audio settings:
  - **Speaker:** plays a test sound until the button is pressed again. Below, the
    speaker can be chosen if there are several and the browser supports it. In
    some browsers, e.g. Firefox, press **Choose speaker** to add one to the list.
  - **Microphone:** shows the live signal, and the microphone can be chosen. It is
    switched at once, also while you are connected.
  - Both choices are kept in this browser. If the device is not there, the default
    one of the system is used until it is back. For the speaker a note tells so. In
    browsers with **Choose speaker** press it to use the former one again, e.g.
    after the page was loaded anew.
- **Server:** the server of this page. The dot shows the state: green = connected,
  yellow = connected but the server reported a problem, red = not connected.
- **Circle arrows:** reload the page. Login and role are kept.
- **Gear:** opens the [settings](#38-settings).
- **LOGOUT:** closes the microphone, saves the state and returns to the login
  page.

### 3.8 Settings

The gear in the menu opens the settings panel on the right. The top shows the
client version, and the keyset if the address of the page names one.

**PTT**
- **lock PTT:** ticked = toggle mode, not ticked = PTT mode
  (see [3.4](#34-monitoring-and-talking)).
- **registered HID:** the USB devices registered as PTT trigger.
- **Add HID:** registers a USB device. The browser opens a dialog to select it.
  The button is disabled if the browser does not support this.

**lock PTT** applies until the page is reloaded, then the value of the system
configuration is used again (see [5](#5-client-configuration)). A registered USB device
is remembered by the browser.

### 3.9 What is remembered

- **Login and role** are kept in the tab of the browser. After a reload the client
  logs in again by itself, until you log out. A new tab, or a browser which was
  closed, needs the password again. So does a client which was not connected for
  50 minutes, and each one 24 hours after its login. A duplicated tab is a client of
  its own and needs the password as well.
- **Loop states, volumes and the current page** are stored on the server for
  each user and role. After the next login the same loops are on, with the same
  volume.
- **Several clients with the same user and role** follow each other: switching a
  loop or changing a volume on one device changes it on the others. This includes a
  change of the page: the loops which are left are switched off on the others as well,
  but these stay on their page. A device joins only loops of the page it shows. The
  microphone is not shared. Opening it on one device does not open it on the
  others.
- If the administrator removes the user, or takes the role away, the client is
  disconnected. If the role loses a loop, the client leaves this loop.
- If the password is changed, the client is disconnected, and the new password is
  needed.
- **Messages of the client** (what the browser shows in its console) are sent to
  the control service to find errors, without passwords, see
  [4.6](#46-log-messages).

### 3.10 Connection loss

- If the connection to the server is lost, a loading screen with a message is shown
  (*"Server closed connection. Trying to reconnect..."* or *"Client disconnected!
  Trying to repair connection..."*). The client reconnects by itself, it tries every few
  seconds.
- Nobody hears you until then: the message stays, and the PTT button does not turn
  green, whatever is pressed. If the trigger is still held once the client is
  connected again, you are heard again, and the button turns green.
- *"Audio connection interrupted, nobody hears you! Waiting for it..."*: the server is
  there, but no audio reaches it. If this lasts longer than 10 seconds, the client
  connects again.
- *"No audio connection: ..."* tells why the server gave none. The client tries again.
- The **Open Menu** button on the loading screen opens the menu, where the state of
  the server is visible.
- If the server does not accept the stored login any more, the client returns to the
  login page.

The client is always connected to the server whose page was opened. To use another
one, open the page of that server.

### 3.11 Phone calls

Phones can take part in a loop: whoever is on the phone hears the loop, and is heard
in it. This needs the SIP gateway, which is a package of its own (see
[4.7](#47-modules)). The voice client has no telephone button any more: it neither
starts, shows nor ends calls. Incoming calls are connected with their loop without
being answered by anybody, but only those the administrator allowed.

---
### 3.12 Merged loops

Two loops can be merged: what is said in one of them is heard in the other one as
well, by everybody who listens there. All users see it: the tile of a merged loop
shows a yellow line *merged with* and the name of the other loop. If it is red and
begins with *no audio*, the merge exists, but no audio is exchanged at the moment.

The button with the two arrows opens the list **Merged loops**, with the
number of merges next to it. It is shown only if merging is switched on for the
installation.

- **Merge two loops:** choose two loops and press **MERGE**. Only loops in which your
  role may talk are offered, and a loop can be merged with one other loop at a time.
- **End a merge:** press **END** next to it. Every user can end every merge, also of
  loops the role does not have.

A merge changes neither who may talk in a loop nor its list of participants. All
merges end when the server is restarted.

## 4. Administration

The services, and all users, roles, loops, projects and domains, are set up at
one place: the web page of the control service `ov_cc`, for all voice servers
connected to it. Each change of users, roles and loops is sent to all of them at once. A voice server which is not connected
gets the changes as soon as it is. There is no admin client at the voice servers
any more.

### 4.1 Login

- Open `https://<control server>:1445/` and log in with an administrator account,
  a user of the role `admin` of a domain or project.
- Use the **name** of the server, not its IP address: browsers refuse a second
  factor at an IP address. The name has to be the one the installation was
  configured with (`ov_config.sh <name>`).
- The user of a new installation is `admin`. Its password is created by
  `ov_config.sh`, which shows it once at its end.
- A second factor (Touch ID, Windows Hello or a security key) is required. It is
  set up with the first login, if an administrator allowed it: the user `admin` of
  a new installation may, for each other user press **Reset** in the column
  *Authenticator* of the view [Users](#43-users-roles-and-loops) first.
- If an authenticator is lost, another administrator resets it at the same place.
  The user is signed out everywhere, and sets up a new one with the next login. If
  nobody else can do so, see the file `reset_mfa` in `docs/configuration.md`.
- **Sign out** is next to the name of the user, in the blue header.
- The pages are chosen in the header as well: **Services**, **Users and loops**,
  **Clients**, and one for each installed [module](#47-modules). **Clients** shows
  who is connected to each vocs server, and sends messages to the voice clients,
  e.g. to reload them.
- What an administrator can use:

  | Administrator | Pages |
  |---|---|
  | of the control (`control/admins` in `/etc/openvocs/ov_cc/config.json`, the user `admin` of a new installation) | all, **Users and loops** only if they are administrator of a domain or project as well |
  | of a domain | **Users and loops**, and **Clients** with the clients of the domain |
  | of a project only | **Users and loops** |

### 4.2 Services

For administrators of the control the page starts with the list of the services, for all
others with **Users and loops**. Each service connects to the control service and gets
its configuration there.

| Column | Meaning |
|---|---|
| Name | Name of the service, the name of its host by default |
| Service | vocs server, ICE proxy, mixer, voice detection, loop merge, or interconnect, and the ones of installed [modules](#47-modules), e.g. the SIP gateway |
| Connection | Whether it is connected. Services of the same kind and name are counted, e.g. *Connected (10)* for ten mixers. |
| Configuration | *Saved*, or *None*. A service without a configuration waits for one. |

- **Refresh list** loads the list again, it is not updated by itself.
- **New configuration** creates one for a service, which does not need to be
  connected yet. **Create** and **Edit** open the configuration of a service in
  the list.
- A configuration is edited as **Form** or as **JSON**. The form has the common
  settings with a short help. Whatever it does not know is kept.
- If somebody else changed the configuration meanwhile, yours is not saved: go back, open
  it again and enter your changes once more.
- **Save configuration** sends it to the service at once, and the service
  restarts:

| Service | Saving its configuration |
|---|---|
| vocs server | every client has to connect again |
| ICE proxy | the audio of its users is interrupted |
| Mixer | all mixers of this name restart, the audio of their users is interrupted |
| Voice detection | which loops are active is unknown for a moment |
| Loop merge | no audio is exchanged between merged loops for a moment |
| Interconnect | the loops are disconnected from the other instance for a moment |

- **Remove configuration** does not stop a running service: it goes on with the
  former one until it is restarted.
- If a service cannot use its configuration, the reason is in its log.

An installation made with `ov_config.sh` has a configuration for the vocs server,
the ICE proxy, the mixers, the voice detection and the loop merge already. The **interconnect**
connects loops with another OPENVOCS® instance. It has to be configured here, and
its service has to be started in addition.

### 4.3 Users, roles and loops

Press **Users and loops** in the header.

Rights:

- A **domain administrator** can edit the domain, all its projects and
  everything in them.
- A **project administrator** can edit their projects only.

With **Edit** a domain or project is selected, with **Show** the lists are
limited to one project and what is part of its domain.

| View | Used for |
|---|---|
| Domain and projects | Names, new projects. New domains: administrators of the control only |
| Users | Names and passwords, resetting authenticators, LDAP import |
| Roles | Names of the roles |
| Loops | Names and multicast addresses. Each loop needs its own address and port, the next free port is suggested. |
| Users in roles | Matrix: each user is a row, each role a column. Select the roles a user may log in with. |
| Loops of roles | Matrix: each loop is a row, each role a column. Click a field to change what the role may do: **None**, **Listen**, or **Talk** (listen and talk). |
| JSON | All of it as text. Needed for what has no view, e.g. the layouts, or the rights for phone calls. |

- The layout is part of the role: `"layout" : { "<loop id>" : [ { "page" : 1, "row" : 1, "column" : 1 } ] }`,
  with one entry for each place the loop is shown at.
- An ID cannot be changed later, and is used once only.
- Whatever is *part of* the domain is available in all of its projects.
- Users of the role `admin` are the administrators of the domain or project this
  role is part of.

### 4.4 Saving

Changes are kept in the browser until **Save changes** is pressed. If somebody
else saved changes meanwhile, yours are not saved: discard them to load the new
state, and enter them again.

- Voice clients which are logged in stay connected. They show new and renamed
  loops and roles after a reload.
- What is taken away is gone at once: the client of a user who was removed or lost
  the role is disconnected, and a loop the role may not use any more is left.
- With a new password the user is logged out, at the control page and in the voice
  clients.
- A new password needs at least 12 characters, unless configured otherwise. To change
  your own one, enter your current password as well.

### 4.5 LDAP

- **Import users from LDAP** in the view *Users* imports the users (and the
  roles, if configured) into the domain of the configuration. They may be
  imported daily as well. Both is done by the control service only, with
  `control/ldap` in `/etc/openvocs/ov_cc/config.json`.
- Passwords of these users are set in LDAP. While `control/ldap` is switched on, no
  password can be changed at the control page, also none of the other users.
- A user who exists in LDAP but has not been imported cannot log in.
- Users log in to a voice server with LDAP if it is switched on in the
  configuration of the vocs server, see [4.2](#42-services).

### 4.6 Log messages

The control service keeps the messages of all services connected to it, and of the
voice clients. They are encrypted, and removed after 10 days, or earlier if they
need more than 10 GB (2.5 GB for the ones of the voice clients). Both limits are set with `control/messages` in
`/etc/openvocs/ov_cc/config.json`.

They are shown at the host of the control service with:

```
sudo ov_cc_log -k /var/lib/openvocs/ov_cc/log.key /var/log/openvocs/messages
```

The messages are stored in a directory for each host and process
(`<host>/<pid>`, with `.client` added for the voice clients), which may be given instead to show these only. A browser cannot
tell the name of its host: its messages are stored with a random name
(`browser-...`), unless the voice client was opened once with a name, e.g.
`https://<server>/app/vocs/?host=console1`.

If a service sends the messages of very many processes at the same time, e.g. of
many voice clients, some of them are stored in `<name of the service>/0.client`
instead. They still name their own host and process.

Keep the key file `log.key`: without it the messages cannot be read. Messages
written by this version cannot be read by an `ov_cc_log` of an earlier one.

### 4.7 Modules

Further functions are packages of their own. Once installed, each one adds its
pages to the header of the control page. There is no other login for them.

| Page | Package | Used for |
|---|---|---|
| SIP | `openvocs-sip-gateway` | SIP gateways, which connect phone calls with loops, and SIP for the users of a vocs server |
| PBX | `openvocs-pbx` | A telephone system: SIP phones, phones in browsers, SIP providers, voicemail |
| Recorder | `openvocs-recorder` | Recording at the vocs server, recorders which are connected |
| Recorded loops | `openvocs-recorder` | Select the loops to be recorded |
| Recordings | `openvocs-recorder` | Find, play and export recordings, see [4.8](#48-recordings) |
| Overview | `openvocs-pro` | Everything which is connected, see [4.9](#49-overview) |
| SIEM | `openvocs-pro` | Passes on logins, changes and log messages to a SIEM |
| Fail2ban | `openvocs-pro` | Bans addresses after failed logins: 5 within 10 minutes, for an hour |

- The pages have forms as the services do, see [4.2](#42-services). The help at
  the fields tells what to enter.
- Some parts are configured in the config file of `ov_cc` or of the recorders,
  which cannot be changed from the web page. The page then shows a **text** for
  this file, and where to put it: nothing is saved. Restart the service after
  the file was changed.
- If a module cannot be loaded, the page tells so after the login. All others
  work without it.
- With **Fail2ban**, all users behind one NAT share their address: a ban hits all
  of them. Exceptions are set with `ignoreip` in
  `/etc/fail2ban/jail.d/openvocs.local`.

**Rights for phone calls** are part of the loop, and set in the view *JSON* of
[Users and loops](#43-users-roles-and-loops):

```
"sip" : {
    "roles"     : { "flight" : true, "guest" : false },
    "whitelist" : [ { "caller" : "1234", "callee" : "openvocs" } ]
}
```

- `roles`: `true` is for roles which may start and end calls, `false` for those
  which may only see them. Any other role may do neither. Each role needs a right in the
  loop as well. Without `roles`, all roles with a right in the loop may start and end
  calls.
- `whitelist`: who may call the loop. `caller` is the number of the phone,
  `callee` the number it calls, `*` is anybody. `valid_from` and `valid_until` limit the time,
  e.g. `"2026-12-01T00:00:00Z"`. All other incoming calls are refused.

### 4.8 Recordings

**Recorded loops** lists all loops the administrator may edit. A selected loop is
recorded whenever somebody talks, until it is deselected. Each change is saved at
once. A loop without a multicast group cannot be recorded, and there has to be one
recorder for each loop recorded at the same time.

**Recordings** finds what was recorded. All times are **UTC**.

1. Enter the time (**From**, **To**, or one of *Last hour*, *Last 24 hours*,
   *Last 7 days*) and select the loops. Optionally, only recordings with a certain
   user are found, or only those in which this user talked.
2. Press **Search recordings**.

The result is shown as

- **Timeline:** one row for each loop, with what was recorded, and when somebody
  talked. Drag across it to select a time. Click a recording to find it in the
  table.
- **Export the selected time:** **Export as MP3** saves one file for each loop.
  All of them have the same length, with silence where nothing was recorded, so
  they can be played side by side. **Listen** plays the time here, if it is of one
  loop only. The longest time is 4 hours, unless configured otherwise.
- **Recordings:** a table with begin, length, loop and who talked. **Listen** and
  **Save MP3** are for this recording.

If parts could not be read, e.g. because their recorder is not connected, they are
silent in the file, and the page tells which ones are missing.

The same page is available on its own at
`https://<control server>:1445/modules/recordings/`, with the same login.

Recordings are kept for ever, unless a number of days is configured: the disk of
the recorders has to be watched.

### 4.9 Overview

Draws each vocs server with its voice clients, ICE proxies, mixers, SIP gateways
and recorders. The drawing follows what happens, without a refresh.

- Drag to turn it, right mouse button to move it, Ctrl and mouse wheel to zoom.
- **Find by name** marks what has this name.
- Select anything to see more about it, and its log messages only. Nothing
  selected: the messages of all services are shown, the last ones first.
- **All of them as a list** shows the same as a table, also for browsers which
  cannot show the drawing (it needs WebGL).
- What connected before the overview was installed is missing until the vocs
  server is restarted.

---
## 5. Client configuration

Several things described above depend on the configuration of the installation.
They are set in the file `config_vocs.js` in the web root of the server and
apply to all clients.

| Option | Default | Effect |
|---|---|---|
| `PTT` | `true` | `true`: PTT mode. `false`: toggle mode. |
| `MUTE_KEY`, `MUTE_KEY_DEF`, `MUTE_KEY_NAME` | `true`, space bar | Keyboard key as talk trigger. |
| `MUTE_ON_MOUSE_MIDDLE_CLICK` | `true` | Mouse wheel click as talk trigger. |
| `MUTE_FULLSCREEN_BUTTON` | `false` | Offers fullscreen PTT. |
| `SECURE_VOICE_PTT` | `false` | Microphone with hardware PTT, see [3.4](#34-monitoring-and-talking). |
| `MULTI_TALK` | `false` | Allows talking in several loops at the same time. |
| `ACTIVITY_CONTENT` | `"display_name"` | Shows the display name or the `"username"` of a talking user. |
| `SCREEN_KEYBOARD` | `false` | On-screen keyboard on the login page. |
| `DELAY_STREAM_UNMUTE` | `0` | Milliseconds to wait until the microphone opens after the trigger. |
| `HIDE_PTT_MENU` | `false` | Hides the PTT buttons of the bottom bar. |
| `COLOR_MODE` | `"dark"` | Colours of the page. |
| `DEFAULT_LOOP_VOLUME` | `"50"` | Volume of a loop which was not changed yet. |
| `ICE_SERVERS` | none | STUN and TURN servers, if the server hands out none. Everybody who can open the page can read them. |

The file is optional and is a module: `export default { PTT : false };`. All keys it
does not name keep their default, unknown ones are ignored. The format up to 4.5
(`SIGNALING_SERVERS = [...]`) is not read any more.

---
## 6. Contributors
Here you find the main contributors to the material:

- Markus Töpfer
- Michael Beer
- Anja Bertard
- Tobias Kolb
- Falk Schiffner

## 7. Contact
http://openvocs.org
