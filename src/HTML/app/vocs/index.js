// script of index.html: the server allows no inline scripts (Content-Security-Policy)

import ov_Websocket from "/lib/ov_websocket.js";
import * as ov_Websockets from "/lib/ov_websocket_list.js";
import * as Auth_View from "./views/auth/js/auth.js";
import * as Voice_Client from "./views/loops/js/vocs.js";
import * as ov_Auth from "/lib/ov_auth.js";
import * as ov_Log from "/lib/ov_log.js";

// the console is forwarded to ov_cc, by the first server which is logged in
ov_Log.start("voice_client", () => [ov_Websockets.current_lead_websocket, ...(ov_Websockets.list || [])]);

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

document.addEventListener("DOMContentLoaded", async function () {
	let view_container = document.getElementById("view_container");
	view_container.addEventListener("switch_view", () => {
		Auth_View.remove();
		console.log("switch view: from auth to vocs");
		Voice_Client.render(view_container);
	});

	ov_Websockets.setup_connections(ov_Websocket);

	//initial disconnect handler gets overwritten
	ov_Websockets.on_disconnect(async (websocket, error) => {
		if (error && error.code !== 5000)
			await ov_Websockets.sleep(PERS_ERROR_TIMEOUT, websocket);
		authorize(websocket);
	});

	for (let websocket of ov_Websockets.list)
		authorize(websocket);
});

async function authorize(websocket) {
	await ov_Auth.connect(websocket);

	let session = websocket.session;
	if (session) { //auto login with session
		await ov_Auth.login(session.user, session.session, websocket);
		if (websocket.authenticated && session.role) {
			await ov_Auth.authorize_role(session.role, websocket);
			if (websocket.authorized && view_container.children.length === 0) {
				if (ov_Websockets.current_lead_websocket !== websocket && !ov_Websockets.current_lead_websocket.connected)
					ov_Websockets.switch_lead_websocket(websocket);
				if (ov_Websockets.current_lead_websocket === websocket)
					await Voice_Client.render(view_container);
			}
		}
	}
	if (view_container.children.length === 0) {
		if (ov_Websockets.current_lead_websocket !== websocket && !ov_Websockets.current_lead_websocket.connected)
			ov_Websockets.switch_lead_websocket(websocket);
		if (ov_Websockets.current_lead_websocket === websocket)
			await Auth_View.render(view_container);
	}
}
