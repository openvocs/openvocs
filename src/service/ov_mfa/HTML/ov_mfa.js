/*
 * 	ov_mfa.js
 * 	Author: Markus Töpfer
 *
 *
 *      This JS file expects some ov_websocket with a configure function,
 *      to set itself as protocol for the websocket to consume incoming messages.
 *
 *      ------------------------------------------------------------------------
 *
 *      #GLOBAL Variables
 *
 *      ------------------------------------------------------------------------
 */

// Convert base64url string to Uint8Array (ArrayBuffer)
function base64urlToBuffer(base64url) {
    // Convert base64url to base64
    let base64 = base64url.replace(/-/g, '+').replace(/_/g, '/');
    // Add padding if necessary
    while (base64.length % 4) {
        base64 += '=';
    }
    let binaryString = atob(base64);
    let bytes = new Uint8Array(binaryString.length);
    for (let i = 0; i < binaryString.length; i++) {
        bytes[i] = binaryString.charCodeAt(i);
    }
    return bytes.buffer;
}

// Convert ArrayBuffer to base64url string (needed when sending data back to C server)
function bufferToBase64url(buffer) {
    let bytes = new Uint8Array(buffer);
    let binary = '';
    for (let i = 0; i < bytes.byteLength; i++) {
        binary += String.fromCharCode(bytes[i]);
    }
    let base64 = btoa(binary);
    return base64.replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}


var ov_mfa = {

    // logged every message sent - the password too
    debug: false,
    session: null,          // token of the password step
    authenticated: false,
    client: null,

    create_uuid: function() {
        if (window.crypto && typeof window.crypto.randomUUID === "function") {
            return window.crypto.randomUUID();
        }
        let bytes = new Uint8Array(16);
        window.crypto.getRandomValues(bytes);
        bytes[6] = (bytes[6] & 0x0f) | 0x40;
        bytes[8] = (bytes[8] & 0x3f) | 0x80;
        let hex = Array.from(bytes, b => b.toString(16).padStart(2, "0")).join("");
        return hex.slice(0, 8) + "-" + hex.slice(8, 12) + "-" +
            hex.slice(12, 16) + "-" + hex.slice(16, 20) + "-" + hex.slice(20);
    },

    /* Feedback went to the console only */
    status: function(text, is_error){

        if (is_error)
            console.error("ov_mfa: " + text);
        else
            console.log("ov_mfa: " + text);

        let element = document.getElementById("status");
        if (element)
            element.textContent = text;
    },

    init: function(){

        if (null == ov_websocket){

            console.error("ov_mfa is a protocol for ov_websocket " +
                "some ov_websocket MUST be present!");

        } else {

            console.log("ov_mfa.incoming set as ov_websocket.incoming.")
            ov_websocket.incoming = ov_mfa.incoming;

            /* The session is of the connection: gone with it */
            ov_websocket.closed = function() {

                if (null == ov_mfa.session)
                    return;

                ov_mfa.session = null;
                ov_mfa.authenticated = false;
                ov_mfa.status("disconnected - log in again", true);
            };

            ov_websocket.debug(this.debug);

        }

        this.client = this.create_uuid();

        ov_websocket.connect(null);

    },

    incoming: function(msg){

        /* Expect some JSON message input. */

        if (true == ov_mfa.debug)
            console.log("<-- RECV "+ JSON.stringify(msg, null, 2));

        if (msg.error) {
            if ("mfa_login" == msg.event) {
                ov_mfa.session = null;
                ov_mfa.authenticated = false;
            }
            ov_mfa.status(msg.event + " failed: " +
                (msg.error.description || JSON.stringify(msg.error)), true);
            return;
        }

        if (!msg.response)
            return;

        /* Every step after the password needs the session of the password
         * step: registering needed nothing but a user name before */

        if (msg.response.session)
            ov_mfa.session = msg.response.session;

        if (msg.response.challenge)
            ov_mfa.process_challenge(msg.response.challenge);

        if (msg.response.mfa)
            ov_mfa.process_mfa(msg.response.mfa);

        if (msg.response.mfa_registration_required) {
            ov_mfa.status("no authenticator yet - register one");
            ov_mfa.register();
        }

        if ("mfa_register" == msg.event)
            ov_mfa.status("authenticator registered - log in again");

        if (msg.response.authenticated) {
            ov_mfa.authenticated = true;
            ov_mfa.status("authenticated as " + msg.response.user);
        }

    },

    /* Registers another authenticator. Needs a session: after the password
     * if the user has none yet, else after both factors. */
    register: function(){

        if (null == ov_mfa.session) {
            ov_mfa.status("log in first", true);
            return;
        }

        let request = {
            uuid : ov_mfa.create_uuid(),
            client: ov_mfa.client,
            event: "register",
            parameter: { session: ov_mfa.session }
        }

        ov_websocket.send(JSON.stringify(request));
    },

    login: function(username, password){

        ov_mfa.session = null;
        ov_mfa.authenticated = false;

        if (!username || !password) {
            ov_mfa.status("user and password required", true);
            return;
        }

        ov_mfa.status("checking the password");

        let request = {
            uuid : ov_mfa.create_uuid(),
            client: ov_mfa.client,
            event: "login",
            parameter: {}
        }

        request.parameter.user = username;
        request.parameter.password = password;

        ov_websocket.send(JSON.stringify(request));
    },

    process_challenge: async function (options) {

        options.challenge = base64urlToBuffer(options.challenge);
        options.user.id = base64urlToBuffer(options.user.id);
        (options.excludeCredentials || []).forEach(c => {
            c.id = base64urlToBuffer(c.id);
        });

        // Prompt authenticator (TouchID, Windows Hello, YubiKey)
        let credential = null;

        /* A cancelled prompt was an unhandled rejection, nothing shown */
        try {
            ov_mfa.status("register with your authenticator");
            credential = await navigator.credentials.create({ publicKey: options });
        } catch (error) {
            ov_mfa.status("authenticator not registered: " + error.message, true);
            return;
        }

        // 3. Package response components to send back to your C server
        let credentialPayload = {
            id: credential.id,
            rawId: bufferToBase64url(credential.rawId),
            type: credential.type,
            response: {
                clientDataJSON: bufferToBase64url(credential.response.clientDataJSON),
                attestationObject: bufferToBase64url(credential.response.attestationObject)
            }
        };

        let request = {
            uuid : ov_mfa.create_uuid(),
            client: ov_mfa.client,
            event: "mfa_register",
            parameter: {}
        }

        request.parameter = credentialPayload;
        request.parameter.session = ov_mfa.session;
        ov_websocket.send(JSON.stringify(request));
    },

    process_mfa: async function (options) {

        options.challenge = base64urlToBuffer(options.challenge);
        (options.allowCredentials || []).forEach(c => {
            c.id = base64urlToBuffer(c.id);
        });

        // Ask the authenticator (YubiKey, TouchID, etc.) to sign the challenge
        let assertion = null;

        try {
            ov_mfa.status("confirm with your authenticator");
            assertion = await navigator.credentials.get({ publicKey: options });
        } catch (error) {
            ov_mfa.status("second factor cancelled: " + error.message, true);
            return;
        }

        let assertionPayload = {
            id: assertion.id,
            rawId: bufferToBase64url(assertion.rawId),
            type: assertion.type,
            response: {
                clientDataJSON: bufferToBase64url(assertion.response.clientDataJSON),
                authenticatorData: bufferToBase64url(assertion.response.authenticatorData),
                signature: bufferToBase64url(assertion.response.signature),
                userHandle: assertion.response.userHandle ? bufferToBase64url(assertion.response.userHandle) : null
            }
        };

        let request = {
            uuid : ov_mfa.create_uuid(),
            client: ov_mfa.client,
            event: "mfa_login",
            parameter: {}
        }

        request.parameter = assertionPayload;
        request.parameter.session = ov_mfa.session;
        ov_websocket.send(JSON.stringify(request));
    }
};

ov_mfa.init();

/* the buttons of index.html (no inline handlers: the CSP of the server) */
document.addEventListener("DOMContentLoaded", function () {

    document.getElementById("register").addEventListener("click", function () {
        ov_mfa.register();
    });

    document.getElementById("login").addEventListener("click", function () {
        let pw = document.getElementById("password");
        ov_mfa.login(document.getElementById("username").value, pw.value);
        pw.value = "";
    });
});
