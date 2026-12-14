# Changelog

## Version 3.0.2 - 2026-12-DD

### ADDED
- ov_io: limits `max_websocket_message_bytes` and `max_send_queue_bytes` (default 16 MB each) in the `limits` section of the `io` configuration.
- ov_io: a client which is gone without a close (cable, sleep, crash) is noticed after about 40 seconds.

### CHANGED
- ov_io: a websocket client gets a close frame with a status code if its input is refused (1002 protocol error, 1007 no UTF-8 or no JSON, 1009 too large), and its own close is answered.
- ov_io: a websocket handshake is refused with a HTTP status: 400 invalid, 404 no websocket at this URI, 426 version not supported.
- Frames of a client without mask, with RSV bits set, and invalid control frames are refused (RFC 6455).
- ov_mc_ice_proxy: `multiplexing` is `true` in the default configuration, browsers got no sound without it. All clients use the one UDP port of `external`.
- ov_io_config and ov_websocket_frame_config have new members: modules which use them have to be built again.

### FIXED
- ov_io, ov_webserver_io: use of freed memory for websocket input which is refused or no JSON, and if the connection is closed while its input is processed.
- ov_io: a ping was answered with a text message instead of a pong.
- ov_io: messages of some sizes (last TLS record of more than 16000 bytes) were not processed until the client sent something else.
- ov_io: an incomplete JSON message of a closed connection was set in front of the first message of the next one.
- ov_webserver_io: memory was freed twice for each ping, closing a connection closed a new one with the same socket number later.
- HTTP: whitespace was left within the value of the last header, so some websocket clients could not connect.
- HTTP: the start of a method (`G`) was taken as that method (`GET`).

## Version 3.0.1 - 2026-07-DD

### ADDED
- Implemented mixer spawning ?
- Added autostart for mixers in interconnect ? 
- Added option to import roles from LDAP. Configuration inside ov_mc_vocs/config.json.
- Added explanation on how SIP whitelisting works to SIP admin interface.
#### GUI
- Added fluent UI system icons as font for symbols.
- Users, roles and loops can now be moved between domain and projects scope.
- Added logout button on initial (empty) page to clean session, in case session reconnection fails
- Added logout button on role selection page in vocs ui
- Added optional delay for opening microphone when pressing PTT. Per default DELAY_STREAM_UNMUTE = 0. You can overwriting this value in config_vocs.js.
- Option to select  which speaker and which mic to use.

### CHANGED
- SSL/ov_io ?
- New Webserver ?
- Renamed API events.
#### GUI
- Changed disconnect, reconnect and autologin handling in webclient.
- Merge domain settings and project settings views in admin interface. 
- Changed Admin interface to now display and a edit the whole domain including its projects without having to return to the landing page.
- Change storage and handling of the domain data in admin interface.
- Changed saving routine of domain config in admin interface. Only save changes not everything all the time. 
- Only allow access to SIP admin interface, if SIP server is online.
- Auth for LDAP import is now configured inside ov_mc_vocs/config.json. Removed input mask in vocs admin interface. Reload domain from server after manual ldap import.
- Added graphical feedback to manual LDAP import.
- Remove unused users if users and roles are managed over LDAP.
- Changed layout of GUI screen keyboard. Added "Space" to keyboard. Removed "Enter". Added an upper shift option.
- Only display roles in the GUI authorization list that have a defined loop layout. Added scrolling to this list.
- Volume icon in loops change depending on volume.
- Toggle button icon for audio test in vocs settings slider.
- Prevent fttp display to show up on page load for a brief moment.
- Re-add setting to have a locked PTT screen button.
- Change position of "server" and "roles" labels.
- Reorganize settings slider.
- Change defaults to not log events send to and from the server.
- Use default grid layout (5x6), if non was provided by server. 

### FIXED
- Fixed issues with interconnect.
#### GUI
- Fixed font type and size inconsistencies in GUIs.
- Fixed unintentional deleting of users imported from LDAP during project save.
- It is no longer possible to authenticate with LDAP if the user is not imported into openvocs.
- When opening login page the caret is now displayed inside the user field.
- Fixed name display.

### REMOVED
#### GUI
- Remove landing page in admin interface.
- Remove grouping (and resorting) of nodes in rbac view

## Version 2.6.2 - 2026-05-08

- Recorder fixes added. 
- Recordings will be stored permanently on save in user interface.