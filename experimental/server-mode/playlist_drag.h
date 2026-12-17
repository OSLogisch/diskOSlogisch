/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_PLAYLIST_DRAG_H
#define DISKOS_PLAYLIST_DRAG_H
#define PLAYLIST_DRAG_STYLE \
    ".reorder{touch-action:none;cursor:grab}.reorder:active{cursor:grabbing}.reorderTarget{outline:2px solid var(--accent);outline-offset:-2px}\n"
#define PLAYLIST_DRAG_SCRIPT \
    "function reorderGrip(rows,index,disabled,apply){\n" \
    "    const b=document.createElement('button');b.type='button';b.className='reorder';b.textContent='↕';b.setAttribute('aria-label','Drag track '+(index+1));b.disabled=disabled;\n" \
    "    let pointer=null,target=null;\n" \
    "    function clear(){if(target)target.classList.remove('reorderTarget');target=null;pointer=null}\n" \
    "    function find(ev){const row=document.elementFromPoint(ev.clientX,ev.clientY)?.closest('li[data-track]');return row?.parentNode===rows?row:null}\n" \
    "    b.onpointerdown=ev=>{if(b.disabled||pointer!==null||!ev.isPrimary||ev.button!==0)return;pointer=ev.pointerId;b.setPointerCapture(pointer);ev.preventDefault()};\n" \
    "    b.onpointermove=ev=>{if(ev.pointerId!==pointer)return;const row=find(ev);if(row===target)return;if(target)target.classList.remove('reorderTarget');target=row;if(target)target.classList.add('reorderTarget')};\n" \
    "    b.onpointerup=ev=>{if(ev.pointerId!==pointer)return;const row=find(ev);clear();if(row&&!b.disabled){const to=Number(row.dataset.track);if(to!==index)apply(to)}};\n" \
    "    b.onpointercancel=b.onlostpointercapture=ev=>{if(ev.pointerId===pointer)clear()};return b;\n" \
    "}\n"
#endif
