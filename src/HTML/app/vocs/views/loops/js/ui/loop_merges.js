/***
    ---------------------------------------------------------------------------

    Copyright (c) 2026 Spacecomms GmbH

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

            http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.

    This file is part of the openvocs project. https://openvocs.org

    ---------------------------------------------------------------------------
*//**
    @file           loop_merges.js

    @ingroup        vocs

    @brief          display, create and end merges of loops

    ---------------------------------------------------------------------------
*/
import * as Loop_View from "./loop_view.js";

import * as ov_Connection from "/lib/ov_connection.js";
import * as ov_Vocs from "/lib/ov_vocs.js";
import ov_Loop_Merges from "/lib/ov_data_structure/ov_loop_merges.js";

import ov_Dialog from "/components/dialog/dialog.js";

// error codes of the vocs, see ov_vocs_api.h
const ERROR_TEXT = {
    1003: "Loops cannot be merged at the moment: the merge service is not running.",
    1008: "These loops cannot be merged.",
    1009: "One of the loops is merged already.",
    1011: "This merge was ended already.",
    5004: "You need the permission to talk in both loops."
};

const DOM = {};
const merges = new ov_Loop_Merges();

export function init() {
    DOM.button = document.getElementById("open_merges_button");
    DOM.count = document.getElementById("merges_count");
    DOM.dialog = document.getElementById("merges_dialog");
    DOM.hint = document.getElementById("merges_hint");
    DOM.list = document.getElementById("merges_list");
    DOM.form = document.getElementById("merge_form");
    DOM.loop_a = document.getElementById("merge_loop_a");
    DOM.loop_b = document.getElementById("merge_loop_b");
    DOM.merge = document.getElementById("merge_button");
    DOM.error = document.getElementById("merge_error");

    DOM.button.addEventListener("click", () => {
        show_error();
        DOM.dialog.toggle();
    });

    DOM.loop_a.addEventListener("change", update_form);
    DOM.loop_b.addEventListener("change", update_form);
    DOM.merge.addEventListener("click", merge);

    // the answer to our own request, and each change since
    ov_Connection.addEventListener(ov_Vocs.EVENT.LOOP_MERGES, (event) => {
        const detail = event && event.detail;
        if (detail && !detail.error && merges.update(detail.message))
            redraw();
    });
}

// after each (re)connect, once the loops are drawn
export async function draw() {
    merges.reset();
    const result = await ov_Vocs.collect_loop_merges();
    merges.update(result.response);
    redraw();
}

// ----------------------------------------------------------------------------

function redraw() {
    const count = merges.list.length;

    DOM.button.hidden = !merges.enabled;
    DOM.count.textContent = count || "";
    DOM.button.classList.toggle("merged", count > 0);
    DOM.button.classList.toggle("inactive", merges.list.some(merge => !merges.is_active(merge)));

    for (const page of Loop_View.pages || [])
        for (const loop of page.values)
            loop.merge = merges.partner_of(loop.loop_id);

    if (!merges.enabled)
        DOM.hint.textContent = "This server does not merge loops.";
    else if (!merges.available)
        DOM.hint.textContent = "The merge service is not running: no audio is exchanged between merged loops.";
    else if (count === 0)
        DOM.hint.textContent = "No loops are merged.";
    else
        DOM.hint.textContent = "";

    DOM.list.replaceChildren(...merges.list.map(create_item));
    redraw_form();
}

function create_item(merge) {
    const item = document.createElement("li");
    const text = document.createElement("div");
    const loops = document.createElement("div");
    const info = document.createElement("div");
    const button = document.createElement("button");

    text.className = "merge_text";
    loops.className = "merge_loops";
    info.className = "small_print";

    // names of others: text only, no HTML
    loops.textContent = merge.loops.map(ov_Loop_Merges.name_of).join(" \u21c4 ");
    info.textContent = "by " + merge.user +
        (merge.created ? ", " + new Date(merge.created * 1000).toLocaleString() : "") +
        (merges.is_active(merge) ? "" : " - no audio is exchanged");

    button.textContent = "END";
    button.className = "red_button";
    button.setAttribute("aria-label", "End the merge of " + loops.textContent);
    button.addEventListener("click", async () => {
        button.disabled = true;
        const result = await ov_Vocs.unmerge_loops(merge.id);
        show_error(result.error);
        button.disabled = false; // (gone with the next list)
    });

    text.append(loops, info);
    item.append(text, button);
    return item;
}

// ----------------------------------------------------------------------------

function redraw_form() {
    const loops = merges.mergeable(Loop_View.role_loops);
    fill(DOM.loop_a, loops, 0);
    fill(DOM.loop_b, loops, 1);
    DOM.form.hidden = !merges.available || loops.length < 2;
    update_form();
}

// what was chosen is kept
function fill(select, loops, fallback) {
    const chosen = select.value;
    select.replaceChildren(...loops.map(loop => {
        const option = document.createElement("option");
        option.value = loop.id;
        option.textContent = loop.name;
        return option;
    }));
    if (loops.some(loop => loop.id === chosen))
        select.value = chosen;
    else if (loops[fallback])
        select.value = loops[fallback].id;
}

function update_form() {
    DOM.merge.disabled = !DOM.loop_a.value || !DOM.loop_b.value ||
        DOM.loop_a.value === DOM.loop_b.value;
}

async function merge() {
    DOM.merge.disabled = true;
    const result = await ov_Vocs.merge_loops(DOM.loop_a.value, DOM.loop_b.value);
    show_error(result.error);
    update_form();
}

function show_error(error) {
    DOM.error.textContent = !error ? "" :
        ERROR_TEXT[error.code] || "Failed: " + (error.description || "unknown error");
}
