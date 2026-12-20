// source: https://developer.mozilla.org/en-US/docs/Web/Progressive_web_apps/Guides/Caching
// Any copyright is dedicated to the Public Domain: https://creativecommons.org/publicdomain/zero/1.0/

const cache_name = "openvocs_v2"

/* What may be kept on the disk of a console: the static files of the app of
 * this origin, never anything else (answers of an API, files of others) */
const STATIC = /\.(html|js|mjs|css|svg|png|jpg|jpeg|gif|ico|webp|woff2?|ttf|json|webmanifest|wav|mp3|ogg)$/i;

function cacheable(request) {
    if ("GET" !== request.method) return false;
    const url = new URL(request.url);
    return (url.origin === self.location.origin) &&
        (url.pathname.endsWith("/") || STATIC.test(url.pathname));
}

/* Keep an answer which is a static file of this origin (a failure to keep it
 * is no failure of the answer) */
async function store(request, response) {
    if (!response.ok || ("basic" !== response.type)) return;
    const control = response.headers.get("Cache-Control") || "";
    if (/no-store|private/i.test(control)) return;
    try {
        const cache = await caches.open(cache_name);
        await cache.put(request, response);
    } catch (error) {
        // full, or not allowed: served from the network only
    }
}

async function network_first(request) {
    try {
        const network_response = await fetch(request);
        store(request, network_response.clone());
        return network_response;
    } catch (error) {
        const cached_response = await caches.match(request);
        return cached_response || Response.error();
    }
}

async function cache_first(request) {
    const cached_response = await caches.match(request);
    if (cached_response) {
        return cached_response;
    }
    try {
        const network_response = await fetch(request);
        store(request, network_response.clone());
        return network_response;
    } catch (error) {
        return Response.error();
    }
}

async function cache_first_with_refresh(request) {
    const network_response_promise = fetch(request).then(async (network_response) => {
        store(request, network_response.clone());
        return network_response;
    });

    const cached_response = await caches.match(request);
    if (cached_response)
        return cached_response;
    return await network_response_promise;
}

self.addEventListener("fetch", (event) => {
    // anything else is not touched at all: the browser fetches it as always
    if (cacheable(event.request))
        event.respondWith(network_first(event.request));
});

self.addEventListener("activate", (event) => {
    event.waitUntil(
        caches.keys().then((cache_names) => {
            return Promise.all(
                cache_names.map((name) => {
                    if (name !== cache_name)
                        return caches.delete(name);
                }),
            );
        }),
    );
});