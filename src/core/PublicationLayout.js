// Called only by the reader host, with a JSON object as the sole argument.
// No author script, event attribute, locator string or CSS is evaluated as code.
(function (opt) {
    "use strict";
    const root = document.documentElement;
    const body = document.body || document.querySelector("body");
    if (!root || !body || document.querySelector("parsererror")) return {error: true};
    const sc = document.scrollingElement || root;
    const key = Symbol.for("MoRead.PublicationLayout");
    const state = window[key] || (window[key] = {});
    const clamp = (x, a, b) => Math.min(b, Math.max(a, x));
    const makeStyle = css => {
        const node = document.createElementNS("http://www.w3.org/1999/xhtml", "style");
        node.textContent = css;
        (document.head || root).appendChild(node);
        return node;
    };

    // Page-break aliases in EPUB 2 and modern fragmentation rules describe
    // pages. On-screen columns are the fragmentation context in paged mode.
    function pageBreaks() {
        const seen = new Set();
        let budget = 32000;
        function map(style) {
            if (!style) return;
            for (const prop of ["break-before", "break-after", "break-inside"]) {
                const value = style.getPropertyValue(prop);
                let next;
                if (["page", "left", "right", "recto", "verso", "always"].includes(value)) next = "column";
                else if (value === "avoid-page") next = "avoid-column";
                if (next) {
                    const priority = style.getPropertyPriority(prop);
                    state.breaks.push([style, prop, value, priority]);
                    style.setProperty(prop, next, priority);
                }
            }
        }
        function sheet(s, depth) {
            if (!s || depth > 12 || seen.has(s)) return;
            seen.add(s);
            let rules;
            try { rules = s.cssRules; } catch (_) { return; }
            if (!rules) return;
            for (const rule of rules) {
                if (--budget < 0) break;
                if (rule.type === CSSRule.STYLE_RULE) map(rule.style);
                if (rule.styleSheet) sheet(rule.styleSheet, depth + 1);
                if (rule.cssRules) sheet(rule, depth + 1);
            }
        }
        for (const s of document.styleSheets) sheet(s, 0);
        for (const el of body.querySelectorAll("[style]")) {
            if (--budget < 0) break;
            map(el.style);
        }
    }

    function fixedStyle() {
        const meta = document.querySelector("meta[name='viewport' i]")?.content || "";
        const w = Number(meta.match(/(?:^|[\s,;])width\s*=\s*([\d.]+)/i)?.[1]) || opt.width || innerWidth;
        const h = Number(meta.match(/(?:^|[\s,;])height\s*=\s*([\d.]+)/i)?.[1]) || opt.height || innerHeight;
        const width = clamp(w > 0 ? w : innerWidth, 1, 32000);
        const height = clamp(h > 0 ? h : innerHeight, 1, 32000);
        const scale = clamp(Math.min(innerWidth / width, innerHeight / height) * opt.zoom, 0.01, 20);
        const x = Math.max(0, (innerWidth / scale - width) / 2);
        const y = Math.max(0, (innerHeight / scale - height) / 2);
        return "html{margin:0!important;padding:0!important;overflow:auto!important;scrollbar-width:none!important;}"
            + "body{position:relative!important;box-sizing:border-box!important;overflow:hidden!important;"
            + "max-width:none!important;max-height:none!important;min-width:0!important;min-height:0!important;"
            + "width:" + width + "px!important;height:" + height + "px!important;"
            + "margin:" + y + "px " + x + "px!important;zoom:" + scale + "!important;}";
    }

    if (opt.reflow) {
        for (const [style, prop, value, priority] of state.breaks || [])
            style.setProperty(prop, value, priority);
        state.breaks = [];
        state.layout?.remove();
        state.user?.remove();
        let css = "html{scroll-behavior:auto!important;overflow-anchor:none;scrollbar-width:thin;}"
            + "*,*::before,*::after{animation:none!important;transition:none!important;}";
        if (opt.fixed) {
            css += fixedStyle();
        } else {
            // Custom CSS is always inserted as stylesheet text, never via
            // innerHTML. CSP and the resource handler also apply to url().
            state.user = makeStyle(opt.css || "");
            const computed = getComputedStyle(body);
            const mode = opt.mode || computed.writingMode;
            const direction = computed.direction;
            const vertical = /^(vertical|sideways)/.test(mode);
            css += "html,body{writing-mode:" + mode + "!important;direction:" + direction + "!important;}";
            if (opt.paged) {
                pageBreaks();
                const gap = vertical ? 44 : 64;
                css += "html{margin:0!important;padding:0!important;border:0!important;width:100vw!important;"
                    + "height:100vh!important;overflow:auto!important;scrollbar-width:none!important;}"
                    + "body{box-sizing:border-box!important;margin:0!important;padding:22px 32px!important;"
                    + "max-width:none!important;min-width:0!important;width:100vw!important;max-height:none!important;"
                    + "min-height:0!important;height:100vh!important;column-count:1!important;column-width:auto!important;"
                    + "column-gap:" + gap + "px!important;column-fill:auto!important;overflow:visible!important;}"
                    + ":where(img,svg,video,figure,table,pre,math){max-inline-size:100%;break-inside:avoid;}"
                    + ":where(img,svg,video){max-block-size:calc(100% - 2px);object-fit:contain;}"
                    + ":where(h1,h2,h3,h4,h5,h6){break-after:avoid;}"
                    + ":where(p){orphans:2;widows:2;}";
            } else {
                css += "html{overflow:auto!important;}"
                    + ":where(img,svg,video,figure,table,pre,math){max-inline-size:100%;}";
            }
        }
        state.layout = makeStyle(css);
    }

    const computed = getComputedStyle(body);
    const vertical = /^(vertical|sideways)/.test(computed.writingMode);
    const rtl = computed.direction === "rtl";
    const dx = Math.max(0, sc.scrollWidth - sc.clientWidth);
    const dy = Math.max(0, sc.scrollHeight - sc.clientHeight);
    const columns = opt.paged && !opt.fixed;
    // In a vertical writing mode columns follow the vertical inline axis.
    // In continuous mode the block axis is horizontal and can start at right.
    const horizontal = columns ? !vertical : (opt.fixed ? dx > dy : vertical || (dx > dy && dx > 1));
    const reverse = horizontal ? (vertical ? computed.writingMode.endsWith("-rl") : rtl) : vertical && rtl;
    const size = Math.max(1, horizontal ? sc.clientWidth : sc.clientHeight);
    const span = horizontal ? dx : dy;
    const pages = Math.max(1, Math.ceil((span - 2) / size) + 1);
    const offset = () => Math.abs(horizontal ? sc.scrollLeft : sc.scrollTop);
    function moveTo(at) {
        const dest = clamp(at, 0, span) * (reverse ? -1 : 1);
        if (horizontal) sc.scrollLeft = dest;
        else sc.scrollTop = dest;
    }

    // A chapter index is requested only on navigation or a style reset.
    // No note contents, user query or executable text enters the document.
    function indexText() {
        state.nodes = [];
        state.starts = new WeakMap();
        state.length = 0;
        const strings = [];
        const walker = document.createTreeWalker(body, NodeFilter.SHOW_TEXT);
        let node, budget = 48000;
        while ((node = walker.nextNode())) {
            if (--budget < 0 || state.length + node.length > 1500000) {
                state.nodes = [];
                state.starts = new WeakMap();
                state.length = 0;
                return "";
            }
            const el = node.parentElement;
            if (!node.length || !el || el.closest("script,style,noscript,template,textarea,select,[hidden]")) continue;
            const style = getComputedStyle(el);
            if (style.visibility !== "visible" || style.display === "none" || style.fontSize === "0px") continue;
            if (style.display !== "contents" && el.checkVisibility &&
                !el.checkVisibility({checkOpacity:true, checkVisibilityCSS:true})) continue;
            state.starts.set(node, state.length);
            state.nodes.push({node, start:state.length});
            strings.push(node.data);
            state.length += node.length;
        }
        return strings.join("");
    }
    const chapterText = opt.index && !opt.fixed ? indexText() : undefined;
    function blockAnchors() {
        if (!chapterText) return undefined;
        // Use IDs already present in the book. Do not inject a selector
        // or send the host's notes, search terms or IDs to the page.
        const seen = new Map();
        const walker = document.createTreeWalker(body, NodeFilter.SHOW_ELEMENT);
        let element, budget = 48000, chars = 0;
        while ((element = walker.nextNode())) {
            if (--budget < 0) return [];
            const id = element.getAttribute("id");
            if (!id || id.length > 160) continue;
            if (seen.has(id)) { seen.set(id,null); continue; }
            chars += id.length;
            if (chars > 131072 || seen.size >= 4096) return [];
            seen.set(id,element);
        }
        const pairs = [];
        for (const [id,el] of seen) {
            if (!el || !/^(?:p|h[1-6]|li|pre|figcaption|dt|dd|blockquote|div)$/i.test(el.localName)) continue;
            const first=boundary(el,0), last=boundary(el,el.childNodes.length);
            if (first>=0 && first<last) pairs.push([id,first,last]);
        }
        return pairs;
    }
    function boundary(container, offset) {
        if (!state.nodes?.length || !body.contains(container)) return -1;
        const start = state.starts.get(container);
        if (start !== undefined) return start + offset;
        // Drag selection can end at an element boundary after an inline tag.
        const point = document.createRange();
        point.setStart(container,offset);
        point.collapse(true);
        let l=0, r=state.nodes.length;
        while (l<r) {
            const m = (l+r) >>> 1;
            if (point.comparePoint(state.nodes[m].node, 0) < 0) l=m+1;
            else r=m;
        }
        return l===state.nodes.length ? state.length : state.nodes[l].start;
    }
    function rangeFor(a,b) {
        if (!Number.isInteger(a) || !Number.isInteger(b) || a < 0 || b <= a ||
            b > state.length || !state.nodes?.length) return null;
        function lookup(pos) {
            let l=0, r=state.nodes.length;
            while (l+1<r) {
                const m=(l+r)>>>1;
                if (state.nodes[m].start<=pos) l=m;
                else r=m;
            }
            return state.nodes[l];
        }
        const first=lookup(a), last=lookup(b-1);
        if (!first.node.isConnected || !last.node.isConnected) return null;
        const r=document.createRange();
        r.setStart(first.node, a-first.start);
        r.setEnd(last.node, b-last.start);
        return r;
    }
    function selected() {
        if (!state.nodes?.length) return [];
        const sel=window.getSelection();
        if (!sel || sel.isCollapsed || sel.rangeCount!==1) return [];
        const r=sel.getRangeAt(0);
        const a=boundary(r.startContainer,r.startOffset);
        const b=boundary(r.endContainer,r.endOffset);
        return a>=0 && b>a && b-a<=16384 ? [a,b] : [-1,-1];
    }
    const paint = ["yellow","green","blue","pink","underline","note","search","active"];
    function paintRanges(marks) {
        if (!CSS.highlights || typeof Highlight === "undefined") return 0;
        if (!state.palette) state.palette=makeStyle(
            "::highlight(mr-yellow){background:#fce38b;color:#292718}"
            +"::highlight(mr-green){background:#a7e7be;color:#123322}"
            +"::highlight(mr-blue){background:#abdcff;color:#102540}"
            +"::highlight(mr-pink){background:#ffbdd0;color:#42182c}"
            +"::highlight(mr-underline){text-decoration:underline 2px #b87a10}"
            +"::highlight(mr-note){background:#d8d1ff;color:#282155;text-decoration:underline #7147bf}"
            +"::highlight(mr-search){background:#ffe2b2;color:#402012}"
            +"::highlight(mr-active){background:#d65011;color:white}");
        const groups=paint.map(()=>new Highlight());
        // Remove only the reader's previous colour groups. A selection can be
        // moved, recoloured or deleted without reloading the publication.
        for (const name of state.colourNames || []) CSS.highlights.delete(name);
        const colours=new Map();
        let rules="";
        let count=0;
        for (const entry of marks.slice(0,800)) {
            if (!Array.isArray(entry) || entry.length < 3) continue;
            const [start,end,style,rgb]=entry;
            const r=rangeFor(start,end);
            if (!r || !Number.isInteger(style) || !groups[style]) continue;
            let group=groups[style];
            if (style < 6 && typeof rgb==="string" && /^#[0-9a-f]{6}$/i.test(rgb)) {
                const name="mr-"+paint[style]+"-"+rgb.slice(1);
                if (!colours.has(name)) {
                    const custom=new Highlight();
                    custom.priority=style;
                    colours.set(name,custom);
                    const fill=style===4 ? "" : "background-color:"+rgb+"60;";
                    const line=style===4 || style===5 ? "text-decoration:underline 2px "+rgb+";" : "";
                    rules+="::highlight("+name+"){"+fill+line+"}";
                }
                group=colours.get(name);
            }
            group.add(r);
            ++count;
        }
        if (!state.colourStyle) state.colourStyle=makeStyle("");
        state.colourStyle.textContent=rules;
        state.colourNames=Array.from(colours.keys());
        for (const [name,group] of colours) CSS.highlights.set(name,group);
        for (let i=0;i<paint.length;++i) {
            groups[i].priority=i;
            CSS.highlights.set("mr-"+paint[i],groups[i]);
        }
        return count;
    }
    if (Array.isArray(opt.marks)) state.markCount = paintRanges(opt.marks);
    if (opt.clearSelection) window.getSelection()?.removeAllRanges();

    // Only numeric child indexes and UTF-16 offsets are persisted.
    function capture() {
        if (opt.fixed) return {};
        const w = sc.clientWidth, h = sc.clientHeight;
        const visible = r => r.right > 0 && r.bottom > 0 && r.left < w && r.top < h && (r.width || r.height);
        function locationFor(node, start) {
            const path = [start];
            let el = node;
            while (el && el !== body && path.length < 48) {
                const parent = el.parentNode;
                path.unshift(Array.prototype.indexOf.call(parent.childNodes, el));
                el = parent;
            }
            if (el !== body) return null;
            return {path, offset:boundary(node,start), excerpt: node.data.slice(start, start + 48).trim()};
        }
        const range = document.createRange();
        for (const v of [0.045, 0.1, 0.22, 0.4, 0.65]) {
            for (const u of [0.06, 0.18, 0.42, 0.72]) {
                const x = vertical ? (computed.writingMode.endsWith("-rl") ? 1 - v : v) : rtl ? 1 - u : u;
                const y = vertical ? (rtl ? 1 - u : u) : v;
                const point = document.caretRangeFromPoint?.(x * w, y * h);
                const node = point?.startContainer;
                if (!node || node.nodeType !== Node.TEXT_NODE || !body.contains(node) || !node.length) continue;
                const start = Math.min(point.startOffset, node.length - 1);
                range.setStart(node, start);
                range.setEnd(node, start + 1);
                if (!visible(range.getBoundingClientRect())) continue;
                const found = locationFor(node, start);
                if (found?.excerpt) return found;
            }
        }
        // In sparse vertical columns caret hit-testing can return the inline
        // parent or a caret on an adjacent page. Inspect actual text fragments
        // within a bounded neighbourhood instead of recording a false anchor.
        const walker = document.createTreeWalker(body, NodeFilter.SHOW_TEXT);
        let budget = 1200;
        if (state.lastText && body.contains(state.lastText)) {
            walker.currentNode = state.lastText;
            for (let i=0; i<128 && walker.previousNode(); ++i) {}
            if (!walker.previousNode()) walker.currentNode = body;
        }
        let node;
        while (--budget > 0 && (node = walker.nextNode())) {
            if (!node.length || !/\S/.test(node.data)) continue;
            range.selectNodeContents(node);
            if (!visible(range.getBoundingClientRect())) continue;
            let lo=0, hi=node.length;
            while (hi-lo>1 && --budget>0) {
                const mid = Math.floor((lo+hi)/2);
                range.setStart(node,lo);
                range.setEnd(node,mid);
                if (visible(range.getBoundingClientRect())) hi=mid;
                else lo=mid;
            }
            range.setStart(node,lo);
            range.setEnd(node,lo+1);
            if (!visible(range.getBoundingClientRect())) continue;
            const found = locationFor(node,lo);
            if (found?.excerpt) { state.lastText=node; return found; }
        }
        return {};
    }
    function resolve(path) {
        if (!Array.isArray(path) || path.length < 2 || path.length > 48) return null;
        let node = body;
        for (let i = 0; i + 1 < path.length; ++i) {
            node = node?.childNodes[path[i]];
            if (!node) return null;
        }
        const start = path[path.length - 1];
        if (node.nodeType !== Node.TEXT_NODE || start < 0 || start >= node.length) return null;
        const range = document.createRange();
        range.setStart(node, start);
        range.setEnd(node, start + 1);
        return range.getBoundingClientRect();
    }
    function toPlace(rect) {
        const start = horizontal ? (reverse ? size - rect.right : rect.left)
                                 : (reverse ? size - rect.bottom : rect.top);
        const absolute = offset() + start;
        return columns ? Math.floor((absolute + 1) / size) * size : absolute - 12;
    }

    const moved = opt.move || 0;
    let at = offset(), edge = false;
    const resized = state.span !== undefined && Math.abs(state.span - span) > 2;
    const targetRange = opt.focus && rangeFor(opt.focus[0],opt.focus[1]);
    const focus = targetRange?.getClientRects()[0];
    if (focus && opt.selectFocus) {
        const selection=window.getSelection();
        selection.removeAllRanges();
        selection.addRange(targetRange);
    }
    if (focus) {
        at = toPlace(focus);
    } else if (opt.seek) {
        at = (clamp(opt.seek, 1, pages) - 1) * size;
    } else if (moved) {
        edge = moved > 0 ? at >= span - 2 : at <= 2;
        if (!edge) at += moved * size * (columns ? 1 : 0.9);
    } else if (opt.reflow || resized || opt.anchor) {
        let rect;
        if (opt.anchor && location.hash) {
            let id = location.hash.slice(1);
            try { id = decodeURIComponent(id); } catch (_) {}
            const target = document.getElementById(id) || document.getElementsByName(id)[0];
            rect = target?.getClientRects()[0];
        }
        if (!rect && !opt.anchor) rect = resolve(opt.path);
        at = rect && (rect.width || rect.height) ? toPlace(rect) : span * opt.position;
    }
    if (opt.reflow || opt.anchor || moved || opt.seek || resized || focus) {
        if (columns && at < span - 2) at = Math.round(at / size) * size;
        if (opt.reflow && !opt.fixed) {
            if (horizontal) sc.scrollTop = 0;
            else sc.scrollLeft = 0;
        }
        moveTo(at);
    }
    at = offset();
    if (columns && !state.handlers) {
        // The script is host-supplied. A passive publication cannot send
        // messages to the host. Native page commands also work without focus.
        state.handlers = true;
        let last = -Infinity;
        document.addEventListener("wheel", e => {
            if (!state.columnMode || e.ctrlKey || !e.deltaY || e.shiftKey) return;
            if (e.target.closest?.("pre,textarea,select,[contenteditable=true]")) return;
            e.preventDefault();
            if (performance.now() - last < 180) return;
            last = performance.now();
            const p = state.axis;
            const pos = Math.abs(p.x ? sc.scrollLeft : sc.scrollTop);
            const page = Math.round(pos / p.size) + Math.sign(e.deltaY);
            const next = clamp(page * p.size, 0, p.span) * (p.reverse ? -1 : 1);
            if (p.x) sc.scrollLeft = next;
            else sc.scrollTop = next;
        }, {passive:false});
    }
    state.columnMode = columns;
    state.axis = {x:horizontal, reverse, size, span};
    if (opt.reflow || resized || state.offset !== at || opt.anchor || opt.seek || moved || opt.index || focus)
        state.bookmark = capture();
    state.offset = at;
    state.span = span;
    const leaf = at >= span - 2 ? pages : 1 + (columns ? Math.round(at / size) : Math.floor((at + 2) / size));
    return {leaf:clamp(leaf,1,pages), pages, position:span ? at / span : 0, vertical, rtl, edge,
            chapterText, chapterAnchors:blockAnchors(), selection:selected(), offset:state.bookmark?.offset ?? -1,
            focused:!!focus, markCount:state.markCount || 0,
            rightToLeft:computed.writingMode.endsWith("-rl"),
            path:state.bookmark?.path || [], excerpt:state.bookmark?.excerpt || ""};
})
