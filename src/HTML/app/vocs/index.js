// script of index.html: the server allows no inline scripts (Content-Security-Policy)

import ov_Websocket from "/lib/ov_websocket.js";
import * as ov_Connection from "/lib/ov_connection.js";
import * as Auth_View from "./views/auth/js/auth.js";
import * as Voice_Client from "./views/loops/js/vocs.js";
import * as ov_Auth from "/lib/ov_auth.js";
import * as ov_Log from "/lib/ov_log.js";
import { config } from "/lib/ov_config.js";

// the console is forwarded to ov_cc once logged in
ov_Log.start("voice_client", () => ov_Connection.websocket);

if ('serviceWorker' in navigator) {
	// Register the Service Worker
	navigator.serviceWorker.register('./service-worker.js')
		.then(function (registration) {
			console.log('Service Worker registered with scope:', registration.scope);
		})
		.catch(function (error) {
			console.log('Service Worker registration failed:', error);
		});
}

async function boot() {
	let view_container = document.getElementById("view_container");
	view_container.addEventListener("switch_view", show_voice_client);

	let websocket = ov_Connection.setup_connection(ov_Websocket);
	if (!await ov_Connection.hold_client_id(websocket.client_id)) {
		// a duplicate of a tab which is there still: it has a copy of the session,
		// the server took both for one client
		console.log("session of another tab, not used");
		websocket.clear_session();
		websocket = ov_Connection.setup_connection(ov_Websocket);
		await ov_Connection.hold_client_id(websocket.client_id);
	}

	// initial disconnect handler gets overwritten by active view
	ov_Connection.on_disconnect(authorize_again);

	authorize(websocket);
}

async function authorize_again(ws, error) {
	// a clean close (no error) waits as well, as in vocs.js
	const delay = ov_Connection.reconnect_delay(error, config.PERS_ERROR_TIMEOUT);
	if (delay > 0)
		await ov_Connection.sleep(delay);
	authorize(ws);
}

// Nothing is shown, e.g. as a file of the view was not received: once more
async function view_failed(websocket, error) {
	console.error("the view could not be loaded, trying again:", error);
	ov_Connection.on_disconnect(authorize_again);
	if (websocket.connected)
		websocket.disconnect(); // (tells authorize_again)
	else
		authorize_again(websocket);
}

// one at a time: a reconnect while one runs rendered the views twice
// (before boot runs: no use of it before its declaration)
const authorize = ov_Connection.one_at_a_time(authorize_once);

if (document.readyState === "loading")
	document.addEventListener("DOMContentLoaded", boot, { once: true });
else
	boot();

let voice_client_shown = false;

async function show_voice_client() {
	if (voice_client_shown)
		return;
	voice_client_shown = true;
	Auth_View.remove();
	console.log("switch view: to vocs");
	try {
		await Voice_Client.render(document.getElementById("view_container"));
	} catch (error) {
		voice_client_shown = false; // shown with the next connection
		view_failed(ov_Connection.websocket, error);
	}
}

async function authorize_once(websocket) {
	// (not the global of the element id)
	const view_container = document.getElementById("view_container");
	await ov_Auth.connect(websocket);

	// somebody logged in by hand while this waited
	if (websocket.authenticated && view_container.children.length > 0)
		return;

	let session = websocket.session;
	if (session) { // auto login with session
		await ov_Auth.login(session.user, session.session, websocket);
		if (websocket.authenticated && session.role) {
			await ov_Auth.authorize_role(session.role, websocket);
			// (the login may be shown already: the server was not there at first)
			if (websocket.authorized) {
				await show_voice_client();
				return;
			}
		}
	}
	if (view_container.children.length === 0) {
		try {
			await Auth_View.render(view_container);
		} catch (error) {
			view_failed(websocket, error);
		}
	}
}
