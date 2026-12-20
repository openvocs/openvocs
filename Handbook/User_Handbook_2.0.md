<!--
SPDX-FileCopyrightText: 2025 German Aerospace Center (DLR)
SPDX-License-Identifier: Apache-2.0
-->
<div style="text-align: center;">
<img src="images/ov_black.png" alt="OPENVOCS logo" />

# **O P E N V O C S ®**
## User Guide 2.0 - for web client 4.4.2 - Last Update 2026-12-15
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
    * [3.10 Connection loss and backup server](#310-connection-loss-and-backup-server)
    * [3.11 Phone calls](#311-phone-calls)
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
   - Below the form the server, the keyset and the client version are shown.
   - Depending on the configuration an on-screen keyboard is shown.

<img src="images/01_Login.png" alt="Login page" width="40%"/>

3. Select a role by clicking on it. Only the roles assigned to the user are
   listed, without `admin`: this role is for the control page only. **LOGOUT** brings you back to the login form.

<img src="images/02_Role_Selection.png" alt="Role selection" width="40%"/>

4. The voice client starts and loads the loops and the layout of the role.

When the voice client starts, the browser asks for permission to use the
microphone. Allow it. Without a microphone the client shows *"Please connect a
microphone to your device and reload the page!"*

Messages on the login page:

| Message | Meaning |
|---|---|
| *You have entered an invalid username or password.* | Login was refused. The password field is cleared, try again. After three failed logins in a row further ones are refused for up to 30 seconds, with the same message. |
| *Connection to server(s) lost. Please wait.* | The server cannot be reached. The client retries by itself. |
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
- a **warning symbol (⚠)**, only shown when a new login is needed for the backup
  server (see [3.10](#310-connection-loss-and-backup-server)),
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
  [3.5](#35-volume). The screenshot shows a number next to the speaker symbol,
  the current client shows the slider instead.
- **OFF** (bottom right): switches this loop off.
- A loop can have a coloured bar (red, orange or yellow) at its name if the
  administrator marked it as highlighted.
- **Telephone button**: phone calls with the loop, see
  [3.11](#311-phone-calls). It is shown only if telephony is switched on for the
  installation.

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
  opened the microphone, or the voice detection of the server noticed a voice.

<img src="images/04_Loop_Talk.png" alt="Loops in monitoring (blue) and talking (green) state" width="70%"/>

#### Talking

To be heard in a loop, the tile must be green **and** the microphone must be
opened. How the microphone is opened depends on the mode:

- **PTT mode (push to talk):** the microphone is open only while the trigger is
  held.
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

Which mode and which triggers are active at start is set by the system
configuration. They can be changed for the current session in the
[settings](#38-settings).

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

**Microphone with secure voice PTT:** for headsets with a hardware PTT that
switches the microphone itself. The client keeps the microphone open, the
on-screen buttons and the other triggers are disabled, and the talking
indication follows the audio signal.

### 3.5 Volume

Each tile has its own volume slider next to the speaker symbol.

- Range 0 (silent) to 100 (maximum) in steps of 10, default 50.
- The speaker symbol changes with the level.
- The slider can only be used while the loop is switched on.

<img src="images/06_GUI_Vol_Slider_new.png" alt="Volume slider" width="40%"/>

### 3.6 Pages

If a role has more loops than fit on one page, the loops are spread over several
pages. The numbered page buttons are in the lower-right corner.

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
- **Server:** one button per configured OPENVOCS® server.
  - The blue button is the server currently in use.
  - The dot shows the state: green = connected, yellow = connected but the
    server reported a problem, red = not connected (the button is disabled).
  - Click another server to switch to it.
- **Circle arrows:** reload the page. Login and role are kept.
- **Gear:** opens the [settings](#38-settings).
- **LOGOUT:** closes the microphone, saves the state and returns to the login
  page.

### 3.8 Settings

The gear in the menu opens the settings panel on the right. The top shows the
keyset name and the client version.

**audio**
- **Speaker:** plays a test sound until the button is pressed again.
- **Microphone:** shows the live signal of the microphone.

**PTT**
- **lock PTT:** ticked = toggle mode, not ticked = PTT mode
  (see [3.4](#34-monitoring-and-talking)).
- **registered HID:** the USB devices registered as PTT trigger.
- **Add HID:** registers a USB device. The browser opens a dialog to select it.
  The button is disabled if the browser does not support this.

**advanced**
- **microphone with secure voice PTT:** see [3.4](#34-monitoring-and-talking).
  When ticked, the trigger options below are hidden.
- **trigger for PTT / (un)mute:** switch *fullscreen PTT*, *space bar* and
  *mouse wheel click* on or off.

Changes made here apply until the page is reloaded. After a reload the values of
the system configuration are used again (see [5](#5-client-configuration)).

### 3.9 What is remembered

- **Login and role** are kept in the browser. After a reload or a restart of
  the browser the client logs in again by itself, until you log out.
- **Loop states, volumes and the current page** are stored on the server for
  each user and role. After the next login the same loops are on, with the same
  volume.
- **Several clients with the same user and role** follow each other: switching a
  loop or changing a volume on one device changes it on the others. The
  microphone is not shared. Opening it on one device does not open it on the
  others.
- If the administrator removes the user, or takes the role away, the client is
  disconnected. If the role loses a loop, the client leaves this loop.
- If the password is changed, the client stays connected. The new password is
  needed with the next login, also after a reload.
- **Messages of the client** (what the browser shows in its console) are sent to
  the control service to find errors, without passwords, see
  [4.6](#46-log-messages).

### 3.10 Connection loss and backup server

A system can run with a main and a backup server. The voice client is then
connected to both and keeps them in the same state.

- If the connection to the server in use is lost, a loading screen with a
  message is shown (*"Server closed connection. Trying to reconnect..."* or
  *"Client disconnected! Trying to repair connection..."*). The client reconnects
  by itself.
- If the other server is available, the client switches to it automatically and
  the loops can be used again.
- The **Open Menu** button on the loading screen opens the menu, where the
  server state is visible and the server can be switched by hand.
- If a server was restarted and no longer accepts the stored login, the **⚠**
  symbol appears in the bottom bar. Click it and enter your password again
  (*"Re-login to backup server"*) to restore the connection to both servers.
- If no server accepts the login any more, the client returns to the login page.

### 3.11 Phone calls

With telephony, phones take part in a loop: whoever is on the phone hears the
loop, and is heard in it. This needs the SIP gateway, which is a package of its
own (see [4.7](#47-modules)), and the option `SIP` (see
[5](#5-client-configuration)).

The **telephone button** is at the bottom of each tile. It can be used while the
loop is switched on, if the role has the right to do so in this loop, and while a
gateway is connected. A number at the button tells how many calls the loop has.

**Start a call**

1. Press the telephone button. The number pad opens. If the loop has calls
   already, their list opens instead: press the telephone button at its top.
2. Enter the number and press the telephone button below it.
3. The call is listed as *connecting...*. The list closes once somebody
   answered.

**End a call:** press the telephone button of the tile, and the button in front of
the number in the list. The calls are the ones of the loop, not of one user:
everybody with the right to call may end them.

Click next to the number pad or the list to close it.

| Message | Meaning |
|---|---|
| *Please enter a number.* | There is no number to call. |
| *Telephone server offline.* | No SIP gateway is connected. |
| *Call failed.* | The gateway did not accept the call. |
| *Error: ...* | The call was not connected. It leaves the list after 5 seconds. |
| *Hangup failed.* | The call could not be ended, or the role has no right to do so. |

Some roles may only see the calls, not start or end them. Incoming calls are connected with
their loop without being answered by anybody, but only those the administrator
allowed, see [4.7](#47-modules).

---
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
  set up with the first login. If it is lost, press **Reset authenticator** after
  the password was entered, and set up a new one. All other logins of the user at
  the control page end.
- **Sign out** is next to the name of the user, in the blue header.
- The pages are chosen in the header as well: **Services**, **Users and loops**,
  and one for each installed [module](#47-modules).

### 4.2 Services

The page starts with the list of the services. Each one connects to the control
service and gets its configuration there.

| Column | Meaning |
|---|---|
| Name | Name of the service, the name of its host by default |
| Service | vocs server, ICE proxy, mixer, voice detection, or interconnect, and the ones of installed [modules](#47-modules), e.g. the SIP gateway |
| Connection | Whether it is connected. Services of the same kind and name are counted, e.g. *Connected (10)* for ten mixers. |
| Configuration | *Saved*, or *None*. A service without a configuration waits for one. |

- **Refresh list** loads the list again, it is not updated by itself.
- **New configuration** creates one for a service, which does not need to be
  connected yet. **Create** and **Edit** open the configuration of a service in
  the list.
- A configuration is edited as **Form** or as **JSON**. The form has the common
  settings with a short help. Whatever it does not know is kept.
- **Save configuration** sends it to the service at once, and the service
  restarts:

| Service | Saving its configuration |
|---|---|
| vocs server | every client has to connect again |
| ICE proxy | the audio of its users is interrupted |
| Mixer | all mixers of this name restart, the audio of their users is interrupted |
| Voice detection | which loops are active is unknown for a moment |
| Interconnect | the loops are disconnected from the other instance for a moment |

- **Remove configuration** does not stop a running service: it goes on with the
  former one until it is restarted.
- If a service cannot use its configuration, the reason is in its log.

An installation made with `ov_config.sh` has a configuration for the vocs server,
the ICE proxy, the mixers and the voice detection already. The **interconnect**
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
| Domain and projects | Names, new projects and domains |
| Users | Names and passwords, LDAP import |
| Roles | Names of the roles |
| Loops | Names and multicast addresses. Each loop needs its own address and port, the next free port is suggested. |
| Users in roles | Matrix: each user is a row, each role a column. Select the roles a user may log in with. |
| Loops of roles | Matrix: each loop is a row, each role a column. Click a field to change what the role may do: **None**, **Listen**, or **Talk** (listen and talk). |
| JSON | All of it as text. Needed for what has no view, e.g. the layouts, or the rights for phone calls. |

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
- With a new password the user is logged out of the control page. A voice client
  stays connected, but needs the new password for its next login.

### 4.5 LDAP

- **Import users from LDAP** in the view *Users* imports the users (and the
  roles, if configured) into the domain of the configuration. They may be
  imported daily as well. Both is done by the control service only, with
  `control/ldap` in `/etc/openvocs/ov_cc/config.json`.
- Passwords of these users are set in LDAP.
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
  which may only see them. Any other role cannot use the telephone button.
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
| `SIGNALING_SERVERS` | one server, `local` | Servers the clients connect to. One backup server is supported. `PRIME: true` marks the main server, otherwise it is the first one. |
| `PTT` | `true` | `true`: PTT mode. `false`: toggle mode. |
| `MUTE_KEY`, `MUTE_KEY_DEF`, `MUTE_KEY_NAME` | `true`, space bar | Keyboard key as talk trigger. |
| `MUTE_ON_MOUSE_MIDDLE_CLICK` | `true` | Mouse wheel click as talk trigger. |
| `MUTE_FULLSCREEN_BUTTON` | `false` | Offers fullscreen PTT. |
| `SECURE_VOICE_PTT` | `false` | Microphone with hardware PTT, see [3.4](#34-monitoring-and-talking). |
| `MULTI_TALK` | `false` | Allows talking in several loops at the same time. |
| `ACTIVITY_CONTENT` | `"display_name"` | Shows the display name or the `"username"` of a talking user. |
| `SCREEN_KEYBOARD` | `false` | On-screen keyboard on the login page. |
| `DELAY_STREAM_UNMUTE` | `0` | Milliseconds to wait until the microphone opens after the trigger. |
| `SIP` | `false` | Phone calls with loops, see [3.11](#311-phone-calls). Needs the SIP gateway. |
| `RECORDER` | `false` | Not used by the voice client. Loops to be recorded are selected at the control page, see [4.8](#48-recordings). |

To run a backup server, connect both voice servers to the same control service: they
get the same users, roles and loops. Then list both in `SIGNALING_SERVERS`, see
[3.10](#310-connection-loss-and-backup-server).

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
