/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_PLAYLIST_DRAG_H
#define DISKOS_PLAYLIST_DRAG_H
#define PLAYLIST_DRAG_STYLE \
    ".reorder{touch-action:none;cursor:grab}.reorder:active{cursor:grabbing}.reorderTarget{outline:2px solid var(--accent);outline-offset:-2px}\n"
#define PLAYLIST_DRAG_SCRIPT \
    "function reorderGrip(rows,index,disabled,apply){\n" \
    "    const b=document.createElement('button');b.type='button';b.className='reorder';b.innerHTML='<svg class=\"uiIcon icon-grip\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M9 5h6M9 9h6M9 15h6M9 19h6\"/></svg>';b.setAttribute('aria-label','Drag track '+(index+1));b.disabled=disabled;\n" \
    "    let pointer=null,target=null,frame=0,x=0,y=0;\n" \
    "    const scroller=rows.closest('dialog')||document.scrollingElement;\n" \
    "    function mark(row){if(row===target)return;if(target)target.classList.remove('reorderTarget');target=row;if(target)target.classList.add('reorderTarget')}\n" \
    "    function clear(){if(frame)cancelAnimationFrame(frame);frame=0;mark(null);pointer=null}\n" \
    "    function find(){const row=document.elementFromPoint(x,y)?.closest('li[data-track]');return row?.parentNode===rows?row:null}\n" \
    "    function edge(){const r=scroller===document.scrollingElement?{top:0,bottom:innerHeight}:scroller.getBoundingClientRect();const top=Math.max(0,r.top),bottom=Math.min(innerHeight,r.bottom);return y<top+40&&y>=top?-8:y>bottom-40&&y<=bottom?8:0}\n" \
    "    function tick(){frame=0;if(pointer===null||!b.isConnected){clear();return}const dy=edge(),before=scroller.scrollTop;if(dy){scroller.scrollTop+=dy;mark(find());if(scroller.scrollTop!==before)frame=requestAnimationFrame(tick)}}\n" \
    "    function position(ev){x=ev.clientX;y=ev.clientY;mark(find());if(edge()&&!frame)frame=requestAnimationFrame(tick)}\n" \
    "    b.onpointerdown=ev=>{if(b.disabled||pointer!==null||!ev.isPrimary||ev.button!==0)return;pointer=ev.pointerId;try{b.setPointerCapture(pointer)}catch{clear();return}ev.preventDefault();position(ev)};\n" \
    "    b.onpointermove=ev=>{if(ev.pointerId===pointer)position(ev)};\n" \
    "    b.onpointerup=ev=>{if(ev.pointerId!==pointer)return;x=ev.clientX;y=ev.clientY;const row=find();clear();if(row&&!b.disabled&&b.isConnected){const to=Number(row.dataset.track);if(Number.isInteger(to)&&to!==index)apply(to)}};\n" \
    "    b.onpointercancel=b.onlostpointercapture=ev=>{if(ev.pointerId===pointer)clear()};return b;\n" \
    "}\n"
#endif
