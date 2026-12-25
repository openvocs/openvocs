/***
    ---------------------------------------------------------------------------

    Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
    @file           nav.js
    
    @ingroup        components/nav

    @brief          custom web component, extents <nav>

    ---------------------------------------------------------------------------
*/
import * as OV_CSS from "../../css/css.js";

export default class ov_Nav extends HTMLElement {
    constructor() {
        super();
    }

    async connectedCallback() {
        this.dispatchEvent(new CustomEvent("loaded"));
    }

    // attributes -------------------------------------------------------------
    static get observedAttributes() {
        return ["name"];
    }

    set name(text) {
        this.setAttribute("name", text);
    }

    get name() {
        return this.getAttribute("name");
    }

    attributeChangedCallback(name, oldValue, newValue) {
        if (oldValue === newValue)
            return;
        if (name === "name")
            this.#update_name(newValue);
    }

    #update_name(text) {
        let input_list = this.querySelectorAll("input");
        for (let input of input_list) {
            input.name = text;
        }
    }

    // ------------------------------------------------------------------------
    async add_item(id, name, value, selected) {
        let input = (await ov_Nav.template).content.firstElementChild.cloneNode(true);
        let label = (await ov_Nav.template).content.lastElementChild.cloneNode(true);

        input.id = id;
        input.name = this.getAttribute("name");
        input.value = value;

        label.setAttribute("for", id);
        label.querySelector("span").innerText = name;

        this.appendChild(input);
        this.appendChild(label);

        if (selected)
            this.value = value;
    }

    update_item(value, new_name, new_value) {
        let element = this.querySelector('input[value="' + CSS.escape(String(value)) + '"]');
        if (!element)
            return;
        if (new_value)
            element.value = new_value;
        if (new_name) {
            let label = this.querySelector('label[for="' + CSS.escape(element.id) + '"]');
            let span = label ? label.querySelector("span") : null;
            if (span)
                span.innerText = new_name;
        }
    }

    remove_item(value) {
        let selected = this.value === value;
        let element = this.querySelector('input[value="' + CSS.escape(String(value)) + '"]');
        if (element) {
            let label = this.querySelector('label[for="' + CSS.escape(element.id) + '"]');
            this.removeChild(element);
            if (label)
                this.removeChild(label);
            if (selected) {
                let first = this.querySelector("input");
                if (first)
                    this.value = first.value;
            }
        }
    }

    clear() {
        let style = this.querySelector("style");
        this.replaceChildren();
        if (style)
            this.prepend(style);
    }

    highlight(id, value) {
        let element = this.querySelector("#" + CSS.escape(String(id)));
        // (the end is shown for a while: only if there was something)
        if (element && (value || element.classList.contains("highlight"))) {
            element.classList.toggle("highlight", value);
            void element.offsetWidth;
            element.classList.toggle("highlight_end", !value);
        }
    }

    indicate_loading(id, value) {
        let element = this.querySelector("#" + CSS.escape(String(id)) + "+label");
        if (!element)
            return;
        if (value)
            element.classList.add("loading");
        else
            element.classList.remove("loading");
    }

    set value(value) {
        let element = this.querySelector('input[value="' + CSS.escape(String(value)) + '"]');
        if (element) {
            element.checked = true;
            element.dispatchEvent(new Event('change', { bubbles: true }));
            element.scrollIntoView();
        }
    }

    get value() {
        let element = this.querySelector('input:checked');
        if (element)
            return element.value;
        return undefined;
    }

    static style_sheet = OV_CSS.fetch_style_sheet("/components/nav/nav.css");
    static template = OV_CSS.fetch_template('/components/nav/nav.html');
}

customElements.define('ov-nav', ov_Nav);