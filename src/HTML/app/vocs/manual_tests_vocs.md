# LOGIN

## ui - success

* [ ] login button is disabled
* [ ] typ in correct username and password 
* [ ] login button is enabled
* [ ] press on button triggers login
* [ ] enter triggers login
* [ ] after login list of roles is displayed
* [ ] click on role end the authorization process

## ui - authentication error

* [ ] typ in wrong credentials 
* [ ] the password field gets cleared 
* [ ] "You have entered an invalid username or password." is displayed
* [ ] login with correct credentials
* [ ] login succeeds

# LOGIN - VOCS

## success

* [ ] login
* [ ] choose role
* [ ] vocs client gets loaded 

# VOCS

## ui

* [ ] loops display correct number of participants
* [ ] enter loop (recv) -> blue, participants +1
* [ ] switch loop again (send) -> green
* [ ] leave loop -> gray, participants -1
* [ ] enter two loops, one in send
* [ ] switch other to send -> only the second one should be in send. the other switches to recv
* [ ] toggle mute/talk button -> name is displayed in send loop
* [ ] switch other to send -> name is displayed only in new send loop
* [ ] leave loop -> name is no longer displayed (mute/talk button is still active)
* [ ] enter loop in send -> name is displayed again

## PTT devices

With a real gamepad and a real HID device each, a second client listens.

* [ ] press, unplug while pressed -> microphone closed, name no longer displayed
* [ ] the same with a wireless device: switch it off, take out its battery
* [ ] press the device and hold the space bar, unplug the device -> microphone still open until the space bar is released
* [ ] lock PTT (mute button), microphone open, press and unplug -> microphone still open
* [ ] plug in again -> one press works once
* [ ] press, switch to another tab or window while pressed -> microphone closed
* [ ] hold the PTT button with the mouse, stop the server, release over the loading screen -> microphone closed after the reconnect
* [ ] stop the server, press the space bar -> the message of the lost connection stays, PTT button not green; start the server while it is held -> green, name displayed
* [ ] hold PTT, cut the network of the client -> after some seconds "Audio connection interrupted", PTT button not green; connect it again within 10 s -> green, name displayed
* [ ] the same, leave it cut -> after about 11 s more "Client disconnected" or "Server closed connection", not after a minute
* [ ] talk in a loop, take the right to talk (then the loop) away in ov_cc -> the loop shows listening (then not joined); reload the page -> the same
* [ ] microphone with secure voice PTT: press and release the device -> hardware PTT still transmits

## audio devices

* [ ] unplug the chosen USB microphone while talking -> the default one is used; plug in again -> the USB one again
* [ ] withdraw the permission for the microphone, or unplug the only one -> red message, PTT button not green, name no longer displayed; undo it -> message gone
* [ ] secure voice PTT, a headset chosen: unplug it -> red message, the built-in microphone is not used; plug in again -> message gone, it transmits
* [ ] secure voice PTT, the chosen headset unplugged: reload the page -> red message, nothing is transmitted; choose "System default" -> message gone
* [ ] mute the microphone with the system (Chrome), or take a phone call on iOS -> red message, PTT button not green; unmute -> message gone
* [ ] secure voice PTT, "System default" chosen, the headset is the default one: unplug it -> red message; plug in again -> message gone, it transmits
* [ ] unplug the chosen USB speaker -> the loops are heard on the default one; plug in again -> on the USB one
* [ ] Firefox: choose a speaker, reload the page -> note in the audio settings; "Choose speaker" -> it is used again

## verify audio and volume

* [ ] login with two devices on the same server
* [ ] join the same loop
* [ ] speak with first device and listen on the second
* [ ] change volume meter to be high and/or low
* [ ] observe corresponding changes in the audio 

## verify persistence

* [ ] join loops
* [ ] change volume level in a joined loop
* [ ] the volume slider of a not joined loop is disabled
* [ ] logout
* [ ] re-login
* [ ] the same loops are joined as before logout
* [ ] the loops have the same volume level
* [ ] listen to audio to verify the audio level is indeed low

## role change

* [ ] open menu slider
* [ ] select new role
* [ ] user gets logged in in selected role

## client sync - same user-role

* [ ] open two clients with same user-role login
* [ ] switch loop in one client
* [ ] other client should also switch
* [ ] switch volume in active loop
* [ ] other client should also switch
* [ ] both clients show the same page, change the page in one client
* [ ] other client stays on its page, the loops which were left are switched off there
* [ ] activate PTT
* [ ] other client should NOT activate PTT

## client sync - same user, different role

* [ ] open two clients with same user but different roles
* [ ] switch loop in one client. loop should exists in both roles
* [ ] no loop should be switched in second client
* [ ] change volume level in active loop. loop should exists in both roles
* [ ] volume change should not change in second client

## server reconnect

* [ ] stop the server while the login page is shown -> "Connection to server lost. Please wait."
* [ ] start the server -> message gone after some seconds, login succeeds
* [ ] join loops, stop the server -> loading screen "Server closed connection" or "Client disconnected"
* [ ] "Open Menu" on the loading screen -> menu is opened, dot of the server is red
* [ ] start the server -> loading screen disappears after some seconds, same loops joined, dot is green

## server reconnect - audio

* [ ] login with two devices on the same server
* [ ] join the same loop
* [ ] speak with first device and listen on the second
* [ ] restart the server, wait until the loading screen disappears
* [ ] speak with first device and listen on the second

## reload page

* [ ] reload page
* [ ] user should be automatically logged in and role selected

## logout 

* [ ] logout
* [ ] login page should be displayed

## Test session reconnect
* [ ] login as user1 (user1)
* [ ] stop server
* [ ] activate LDAP
* [ ] start server
* [ ] -> user should automatically get logged in again

## Test session reconnect for removed user
* [ ] login as user1 (user1)
* [ ] stop the vocs server
* [ ] remove user1 at ov_cc ("Users and loops", Users, "Remove", "Save changes")
* [ ] start the vocs server
* [ ] -> user should get logged out (user is no longer valid)

## Test Login for users not imported from LDAP
* [ ] create a new user in LDAP
* [ ] DON'T trigger an import, ensure no automatic import is triggered
* [ ] login as this new user
* [ ] -> login should fail

## Logout removed users
* [ ] login as a user
* [ ] remove this user at ov_cc ("Users and loops", Users, "Remove", "Save changes"), or in LDAP and import again ("Import users from LDAP")
* [ ] -> user should get logged out (user is no longer valid)