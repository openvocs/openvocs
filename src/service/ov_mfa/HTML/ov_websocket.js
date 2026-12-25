/*
 * 	ov_websocket.js
 * 	Author: Markus Töpfer
 *
 *      ------------------------------------------------------------------------
 *
 *      #GLOBAL Variables
 *
 *      ------------------------------------------------------------------------
 */

 var ov_websocket = {

    socket: null,
    debug_on: false,

    // sent once the connection is open
    pending: [],

    /*
     *      Websocket functionality
     */

    incoming: function(msg){

        /*
         *  SHOULD be overriden by protocol instance.
         */
        console.log(msg);

    },

    closed: function(){

        /*
         *  MAY be overriden by protocol instance.
         */
    },

    connect: function (address){

        if (null == address) {
            if (window.location.protocol !== "https:") {
                console.error("Protocol: refusing insecure non-HTTPS WebSocket connection");
                return;
            }
            // (ov_mfa answers at / only: not at the path, query or
            // fragment of this page)
            address = "wss://" + window.location.host + "/";
        }

        if (ov_websocket.socket) {
            console.log("Websocket already connected.");
            return;
        }

        console.log('Protocol: try to connect to ' + address);

        let socket = new WebSocket(address);
        ov_websocket.socket = socket;

        socket.onopen = function () {

            console.log('Protocol: connected');

            let pending = ov_websocket.pending;
            ov_websocket.pending = [];
            pending.forEach(message => socket.send(message));
        };

        /* "this" was the WebSocket: ov_websocket.socket was never reset,
         * nothing could be sent after a disconnect, until reloaded */

        socket.onclose = function () {

            console.log('Protocol: disconnected with close');

            if (ov_websocket.socket === socket) {
                ov_websocket.socket = null;
                ov_websocket.pending = [];
            }

            ov_websocket.closed();
        };

        socket.onerror = function (error) {
            console.error(error);
        };

        socket.onmessage = function (payload) {

            let msg = null;

            try {
                msg = JSON.parse(payload.data);
            } catch (error) {
                console.error("Protocol: no JSON received");
                return;
            }

            ov_websocket.incoming(msg);
        };
    },

    /* Was a property and this function of the same name: the first call
     * replaced the function with a boolean */
    debug: function( value ){

        ov_websocket.debug_on = (true == value);
    },

    disconnect: function () {

        if (ov_websocket.socket && ov_websocket.socket.readyState == 1)
            ov_websocket.socket.close();

        ov_websocket.socket = null;
        ov_websocket.pending = [];
    },

    /* Connects if not connected */
    send: function (message){

        if (true == ov_websocket.debug_on)
            console.log("--> SEND "+ message);

        if (null == ov_websocket.socket)
            ov_websocket.connect(null);

        let socket = ov_websocket.socket;
        if (null == socket) {
            console.error("Protocol: not connected, nothing sent");
            return;
        }

        if (WebSocket.OPEN == socket.readyState) {
            socket.send(message);
        } else if (WebSocket.CONNECTING == socket.readyState) {
            ov_websocket.pending.push(message);
        } else {
            ov_websocket.socket = null;
            ov_websocket.connect(null);
            ov_websocket.pending.push(message);
        }
    }
};
