'use strict';

// 本模块只生成独立视觉资源，不读取或修改客户端主程序。
const fs = require('node:fs');
const path = require('node:path');
const zlib = require('node:zlib');
const crypto = require('node:crypto');
const {spawnSync} = require('node:child_process');

const ROOT = path.join(__dirname, 'icons');
const PALETTE = {
  normal: '#6E6E73',
  hover: '#1C1C1E',
  selected: '#7F9EB5',
  disabled: '#8E8E93'
};
// 原客户端决定这些语义状态；皮肤只改变图形，不重新判定在线、发言或静音。
const SEMANTIC_STATUS = {
  "player_off.svg": {
    "state": "online-idle",
    "description": "在线，未发言",
    "lamp": "online"
  },
  "player_on.svg": {
    "state": "speaking",
    "description": "正在说话",
    "lamp": "speaking"
  },
  "player_commander_off.svg": {
    "state": "commander-idle",
    "description": "频道指挥，未发言",
    "lamp": "online",
    "badge": "star"
  },
  "player_commander_on.svg": {
    "state": "commander-speaking",
    "description": "频道指挥，正在说话",
    "lamp": "speaking",
    "badge": "star"
  },
  "player_whisper.svg": {
    "state": "whispering",
    "description": "密语状态，保留独立声波徽记",
    "lamp": "speaking",
    "badge": "whisper"
  },
  "input_muted.svg": {
    "state": "input-muted",
    "description": "麦克风静音",
    "lamp": "input-muted"
  },
  "input_muted_local.svg": {
    "state": "input-muted-local",
    "description": "本地麦克风静音",
    "lamp": "input-muted",
    "badge": "device"
  },
  "hardware_input_muted.svg": {
    "state": "hardware-input-muted",
    "description": "硬件输入静音",
    "lamp": "input-disabled",
    "badge": "lock"
  },
  "output_muted.svg": {
    "state": "output-muted",
    "description": "播放输出静音",
    "lamp": "output-muted"
  },
  "hardware_output_muted.svg": {
    "state": "hardware-output-muted",
    "description": "硬件输出静音",
    "lamp": "output-muted",
    "badge": "lock"
  },
  "away.svg": {
    "state": "away",
    "description": "离开，麦克风与时钟独立标记",
    "lamp": "online",
    "badge": "clock"
  },
  "all_muted_visual.svg": {
    "state": "all-muted-visual",
    "description": "仅在原有输入与输出静音图同时存在时使用的组合视觉",
    "lamp": "all-muted",
    "visualCombinationOnly": true
  },
  "all_muted_local_visual.svg": {
    "state": "all-muted-local-visual",
    "description": "原有本地输入与输出静音图的组合视觉",
    "lamp": "all-muted",
    "badge": "device",
    "visualCombinationOnly": true
  },
  "all_muted_hardware_visual.svg": {
    "state": "all-muted-hardware-visual",
    "description": "原有硬件输入或输出静音图的组合视觉",
    "lamp": "all-muted",
    "badge": "lock",
    "visualCombinationOnly": true
  }
};
const p = d => `<path d="${d}"/>`;
const l = (x1, y1, x2, y2) => `<path d="M${x1} ${y1}L${x2} ${y2}"/>`;
const c = (x, y, r, attributes = '') => `<circle cx="${x}" cy="${y}" r="${r}"${attributes ? ' ' + attributes : ''}/>`;
const r = (x, y, width, height, radius = 2) => `<rect x="${x}" y="${y}" width="${width}" height="${height}" rx="${radius}"/>`;
const slash = p('M4 4L20 20');
const plus = p('M12 6V18M6 12H18');
const minus = l(6, 12, 18, 12);
const cross = p('M7 7L17 17M17 7L7 17');
const check = p('M6 12L10 16L18 8');
const arrowUp = p('M12 19V5M6.5 10.5L12 5L17.5 10.5');
const arrowDown = p('M12 5V19M6.5 13.5L12 19L17.5 13.5');
const arrowLeft = p('M19 12H5M10.5 6.5L5 12L10.5 17.5');
const arrowRight = p('M5 12H19M13.5 6.5L19 12L13.5 17.5');
const user = c(12, 7.1, 3.2) + p('M5.5 20.3v-1.5a6.5 6.5 0 0 1 13 0v1.5');
const users = c(9, 7.1, 3.1) + p('M2.8 20v-1.4a6.2 6.2 0 0 1 12.4 0V20M16.9 4.5a3.1 3.1 0 0 1 0 6M18.2 14.2a5.1 5.1 0 0 1 3 4.6V20');
const mic = r(9, 2.9, 6, 11.3, 3) + p('M6 10.9v1a6 6 0 0 0 12 0v-1M12 17.9v3M8.8 21h6.4');
const speaker = p('M3.8 9.1h4.1L13 5v14l-5.1-4.1H3.8zM16.6 8.2a5.4 5.4 0 0 1 0 7.6M19.3 5.8a8.8 8.8 0 0 1 0 12.4');
const speakerQuiet = p('M3.8 9.1h4.1L13 5v14l-5.1-4.1H3.8z');
const server = r(3.5, 4, 17, 6.4, 2.2) + r(3.5, 13.6, 17, 6.4, 2.2) + c(7, 7.2, .5) + c(7, 16.8, .5) + p('M14.2 7.2h3.2M14.2 16.8h3.2M12 10.4v3.2');
const channel = r(3.7, 4.8, 16.6, 14.4, 3.3) + p('M8 9h8M8 12.8h8M8 16.4h4.8');
const folder = p('M3 7.7A2.7 2.7 0 0 1 5.7 5h3.1l2.1 2h7.4A2.7 2.7 0 0 1 21 9.7v7.6a2.7 2.7 0 0 1-2.7 2.7H5.7A2.7 2.7 0 0 1 3 17.3z');
const document = p('M7 2.9h6.5l5.6 5.6v10.8a1.8 1.8 0 0 1-1.8 1.8H7a1.8 1.8 0 0 1-1.8-1.8V4.7A1.8 1.8 0 0 1 7 2.9zM13.5 3v5.5H19M8.4 12h7.2M8.4 16h5.8');
const chat = p('M5.8 4h12.4A3.2 3.2 0 0 1 21.4 7v7a3.2 3.2 0 0 1-3.2 3.2H10L5.3 21v-3.8A3.2 3.2 0 0 1 2.6 14V7A3.2 3.2 0 0 1 5.8 4z') + p('M7 9h10M7 13h6.2');
const envelope = r(2.8, 5, 18.4, 14, 3) + p('M3.4 6.9l7.5 5.7a1.8 1.8 0 0 0 2.2 0l7.5-5.7');
const bookmark = p('M7 3h10a1.5 1.5 0 0 1 1.5 1.5v16.6L12 17l-6.5 4.1V4.5A1.5 1.5 0 0 1 7 3z');
const shield = p('M12 2.9l8 3.2v5.1c0 4.7-3.3 8.4-8 10.5-4.7-2.1-8-5.8-8-10.5V6.1z');
const lock = r(5.3, 10.1, 13.4, 10.8, 2.8) + p('M8.1 10.1V7a3.9 3.9 0 0 1 7.8 0v3.1M12 14.4v2.4');
const key = c(8, 9, 4) + p('M11 12L20 21M16 17L19 14M19 20L21 18');
const pen = p('M5 17L4 21L8 20L20 8L16 4ZM14 6L18 10');
// 自绘圆角齿轮轮廓，不引用系统专属符号或字体文件。
const gearPoints = Array.from({length:8}, (_,tooth) => [[-11,7.9],[-6,10],[6,10],[11,7.9]].map(([angle,radius]) => {
  const theta=(tooth*45+angle-90)*Math.PI/180;return [12+Math.cos(theta)*radius,12+Math.sin(theta)*radius];
})).flat();
const gearPath = gearPoints.map((point,index) => {
  const previous=gearPoints[(index+gearPoints.length-1)%gearPoints.length],next=gearPoints[(index+1)%gearPoints.length];
  const before=point.map((value,axis)=>value*.76+previous[axis]*.24),after=point.map((value,axis)=>value*.76+next[axis]*.24);
  const value=point=>point.map(number=>number.toFixed(3)).join(' ');
  return (index?'L':'M')+value(before)+'Q'+value(point)+' '+value(after);
}).join('')+'Z';
const gear = p(gearPath) + c(12,12,3.25);
const globe = c(12, 12, 9) + p('M3 12H21M12 3C7.5 7 7.5 17 12 21M12 3C16.5 7 16.5 17 12 21');
const bell = p('M5.1 17.2l1.8-2.9V9.1a5.1 5.1 0 0 1 10.2 0v5.2l1.8 2.9zM9.7 20.1a2.5 2.5 0 0 0 4.6 0');
const magnifier = c(10.4,10.4,6.3) + l(15,15,20.8,20.8);
const refresh = p('M19.5 8A8 8 0 1 0 20 15M20 3V9H14');
const wave = p('M3 12H5L7 6L10 19L13 4L16 15L18 9L20 12H22');
const star = p('M12 3L14.7 8.6L21 9.5L16.5 13.9L17.6 20.2L12 17.2L6.4 20.2L7.5 13.9L3 9.5L9.3 8.6Z');
const eye = p('M2 12C7 5 17 5 22 12C17 19 7 19 2 12Z') + c(12, 12, 2.5);
const tray = p('M4 13L7 5H17L20 13V20H4ZM4 13H8L10 16H14L16 13H20');
const heart = p('M12 21L4.5 13.5C-1 8 5.5 1 12 7C18.5 1 25 8 19.5 13.5Z');
const cube = p('M12 3L21 8V17L12 22L3 17V8ZM3 8L12 13L21 8M12 13V22M7.5 5.5L16.5 10.5');
const warning = p('M12 3L22 21H2ZM12 9V14M12 17.5V18');
const info = c(12, 12, 9) + p('M12 11V17M12 7V7.2');
const music = p('M9 18V5L20 3V16M9 9L20 7') + `<ellipse cx="6" cy="18.5" rx="3" ry="2.5"/><ellipse cx="17" cy="16.5" rx="3" ry="2.5"/>`;
const keyboard = r(2.6, 5, 18.8, 14, 3.2) + p('M6.2 9h.1M10 9h.1M13.9 9h.1M17.7 9h.1M6.2 12.2h.1M10 12.2h.1M13.9 12.2h.1M17.7 12.2h.1M7.3 16h9.4');
const sliders = p('M4 6h16M4 12h16M4 18h16') + r(7,3.3,3.4,5.4,1.7) + r(14,9.3,3.4,5.4,1.7) + r(8,15.3,3.4,5.4,1.7);
const link = p('M10 14L14 10M8 15L6 17A4 4 0 0 1 1 12L6 7A4 4 0 0 1 12 7M16 9L18 7A4 4 0 0 1 23 12L18 17A4 4 0 0 1 12 17');

function badge(kind, x = 18, y = 18) {
  const symbols = {
    add: p('M-2.2 0H2.2M0 -2.2V2.2'),
    remove: l(-2.2, 0, 2.2, 0),
    close: p('M-1.7 -1.7L1.7 1.7M1.7 -1.7L-1.7 1.7'),
    check: p('M-2 0L-0.5 1.6L2.2 -1.6'),
    dot: c(0, 0, 0.8),
    lock: r(-2, -0.5, 4, 3, 0.6) + p('M-1.2 -0.5V-1.3A1.2 1.2 0 0 1 1.2 -1.3V-0.5'),
    user: c(0, -1.1, 1) + p('M-2 2A2 2 0 0 1 2 2'),
    key: c(-.65,-.65,1.1) + p('M.15.15L2 2M1 1L1.7.3'),
    wave: p('M-2 0H-1L0 -2L1 2L2 0'),
    next: p('M-1.7 -2L0.5 0L-1.7 2M1.5 -2V2'),
    pen: p('M-2 2L-1.5 0L1.5 -2L2 -1.5L0 1.5Z'),
    star: p('M0 -2.5L0.7 -0.8L2.5 -0.6L1.2 0.5L1.5 2.3L0 1.4L-1.5 2.3L-1.2 0.5L-2.5 -0.6L-0.7 -0.8Z')
  };
  if (!symbols[kind]) throw new Error(`未知图标角标：${kind}`);
  return `<g transform="translate(${x} ${y})">${c(0, 0, 4.1, 'fill="#FAFBFC" fill-opacity=".88"')}${symbols[kind]}</g>`;
}

function grid() {
  return r(4, 4, 6, 6, 1.2) + r(14, 4, 6, 6, 1.2) + r(4, 14, 6, 6, 1.2) + r(14, 14, 6, 6, 1.2);
}

function face(name) {
  let eyes = c(8, 9, 0.5) + c(16, 9, 0.5);
  let mouth = p('M7 14Q12 19 17 14');
  if (name === 'cool') eyes = r(4.5, 7, 6, 4, 1) + r(13.5, 7, 6, 4, 1) + l(10.5, 8.5, 13.5, 8.5);
  if (name === 'twinkle') eyes = p('M6 9H10') + c(16, 9, 0.5);
  if (name === 'sad') mouth = p('M7 17Q12 12 17 17');
  if (name === 'angry') { eyes += p('M6 6L10 8M14 8L18 6'); mouth = p('M7 17Q12 13 17 17'); }
  if (name === 'laugh') mouth = p('M7 13H17Q17 19 12 19Q7 19 7 13Z');
  if (name === 'scream') mouth = `<ellipse cx="12" cy="15.5" rx="2.3" ry="3.4"/>`;
  if (name === 'skeptical') mouth = l(8, 17, 16, 14);
  if (name === 'stunned') mouth = p('M8 14L16 18M16 14L8 18');
  if (name === 'tongue') mouth = p('M7 13H17M12 13V16A2.5 2.5 0 0 0 17 16V13');
  return c(12, 12, 9.5) + eyes + mouth;
}

// 频道订阅采用锐利勾选徽章，不使用空心单选圆环。
function subscriptionBadge(subscribed,x=18,y=18) {
  const mark=subscribed?'<path d="M-2.2-.15L-.65 1.55 2.35-1.8" stroke-width="1.35"/>':'<path d="M-2.1 0H2.1" stroke-width="1.35"/>';
  return '<g transform="translate('+x+' '+y+')" stroke-linecap="round" stroke-linejoin="round"><rect x="-4.1" y="-4.1" width="8.2" height="8.2" rx="1.3" fill="#FAFBFC" fill-opacity=".96" stroke-width=".85"/>'+mark+'</g>';
}
function semanticArtwork(filename) {
  const status=SEMANTIC_STATUS[filename];if(!status)return null;
  // 原客户端只提供状态结果；资源仅替换麦克风、禁用和扬声器的展示符号。
  const blue=status.lamp==='speaking',fill=blue?'#EAF1F7':'#F4F7FA',border=blue?'#7F9EB5':'#A5B4C1',ink=blue?'#7F9EB5':'#596A79';
  const microphone='<rect x="6.45" y="3.15" width="3.1" height="6.2" rx="1.55"/><path d="M5.05 6.9v1.15a2.95 2.95 0 0 0 5.9 0V6.9M8 11v1.75M6.1 12.75h3.8"/>';
  const shapes={
    online:microphone,
    speaking:'<rect x="6.55" y="3.15" width="2.9" height="6.25" rx="1.45" fill="#7F9EB5" stroke="none"/><path d="M5.15 7v1.1a2.85 2.85 0 0 0 5.7 0V7M8 10.95v1.7M6.25 12.65h3.5M3.45 6.05a4.6 4.6 0 0 0 0 3.85M12.55 6.05a4.6 4.6 0 0 1 0 3.85"/>',
    'input-muted':microphone+'<path d="M3.8 3.6l8.4 8.8" stroke-width="1.25"/>',
    'input-disabled':microphone+'<path d="M5.7 5.55l4.6 4.6M10.3 5.55l-4.6 4.6" stroke-width="1.15"/>',
    'output-muted':'<path d="M3.15 6.3h2.2L8.2 4v7.75l-2.85-2.3h-2.2zM10.3 6.25l2.5 3.5M12.8 6.25l-2.5 3.5"/>',
    'all-muted':'<rect x="3.4" y="4.35" width="2.3" height="4.55" rx="1.15"/><path d="M2.7 7.7v.7a1.85 1.85 0 0 0 3.7 0v-.7M4.55 10.25v1.4M9 6.1h1.25L12 4.65v6.25l-1.75-1.45H9M3.2 3.25l9.5 9.5"/>'
  };
  let drawing='<rect x="1" y="1" width="14" height="14" rx="4" fill="'+fill+'" fill-opacity=".94" stroke="'+border+'" stroke-opacity=".64" stroke-width=".75"/><g fill="none" stroke="'+ink+'" stroke-width="1.1" stroke-linecap="round" stroke-linejoin="round">'+shapes[status.lamp]+'</g>';
  if(status.badge){const marks={star:'<path d="M0-1.65l.5 1.05 1.15.15-.85.8.2 1.15L0 .95l-1 .55.2-1.15-.85-.8L-.5-.6z"/>',whisper:'<path d="M-1.15-1.1q1.2 1.1 0 2.2M.35-1.45q1.65 1.45 0 2.9"/>',device:'<rect x="-1.5" y="-1.25" width="3" height="2.15" rx=".35"/><path d="M0 .9v.75M-1.05 1.65h2.1"/>',lock:'<rect x="-1.1" y="-.05" width="2.2" height="1.7" rx=".35"/><path d="M-.75-.05v-.7a.75.75 0 0 1 1.5 0v.7"/>',clock:'<circle r="1.55"/><path d="M0-.9V0l.8.6"/>'};drawing+='<g transform="translate(12.25 12.25)" fill="none" stroke="'+ink+'" stroke-width=".85" stroke-linecap="round" stroke-linejoin="round"><rect x="-2.4" y="-2.4" width="4.8" height="4.8" rx="1.55" fill="#F5F8FB" stroke="'+border+'"/>'+marks[status.badge]+'</g>';}
  return drawing;
}

// Qt 公开标准图标使用独立角色，不改变原客户端二百一十三项映射。
const EXTRA_STANDARD_ICONS = {
  QT_FILE:'qt-file.svg', QT_FILE_LINK:'qt-file-link.svg',
  QT_FOLDER_CLOSED:'qt-folder-closed.svg', QT_FOLDER_OPEN:'qt-folder-open.svg',
  QT_FOLDER_LINK:'qt-folder-link.svg', QT_FOLDER_LINK_OPEN:'qt-folder-link-open.svg', QT_FOLDER_NEW:'qt-folder-new.svg',
  QT_COMPUTER:'qt-computer.svg', QT_DESKTOP:'qt-desktop.svg',
  QT_DRIVE_FLOPPY:'qt-drive-floppy.svg', QT_DRIVE_HARD:'qt-drive-hard.svg', QT_DRIVE_CD:'qt-drive-cd.svg',
  QT_DRIVE_DVD:'qt-drive-dvd.svg', QT_DRIVE_NETWORK:'qt-drive-network.svg', QT_HOME:'qt-home.svg',
  QT_TITLE_MENU:'qt-title-menu.svg', QT_TITLE_MINIMIZE:'qt-title-minimize.svg', QT_TITLE_MAXIMIZE:'qt-title-maximize.svg',
  QT_TITLE_RESTORE:'qt-title-restore.svg', QT_TITLE_SHADE:'qt-title-shade.svg', QT_TITLE_UNSHADE:'qt-title-unshade.svg',
  QT_TOOLBAR_EXTENSION_HORIZONTAL:'qt-toolbar-extension-horizontal.svg', QT_TOOLBAR_EXTENSION_VERTICAL:'qt-toolbar-extension-vertical.svg',
  QT_DIALOG_START:'qt-dialog-start.svg', QT_DIALOG_END:'qt-dialog-end.svg',
  QT_VIEW_DETAILS:'qt-view-details.svg', QT_VIEW_CONTENTS:'qt-view-contents.svg', QT_VIEW_LIST:'qt-view-list.svg',
  QT_DIALOG_RESET:'qt-dialog-reset.svg', QT_RESTORE_DEFAULTS:'qt-restore-defaults.svg',
  QT_MEDIA_PAUSE:'qt-media-pause.svg', QT_MEDIA_SKIP_FORWARD:'qt-media-skip-forward.svg', QT_MEDIA_SKIP_BACKWARD:'qt-media-skip-backward.svg',
  QT_MEDIA_SEEK_FORWARD:'qt-media-seek-forward.svg', QT_MEDIA_SEEK_BACKWARD:'qt-media-seek-backward.svg',
  QT_DIALOG_YES_ALL:'qt-dialog-yes-all.svg', QT_DIALOG_NO_ALL:'qt-dialog-no-all.svg', QT_DIALOG_SAVE_ALL:'qt-dialog-save-all.svg',
  QT_DIALOG_ABORT:'qt-dialog-abort.svg', QT_DIALOG_IGNORE:'qt-dialog-ignore.svg'
};
function standardArtwork(name) {
  const openFolder=p('M3.2 7.5A2.5 2.5 0 0 1 5.7 5h3.2l2 2h7.4a2 2 0 0 1 2 2v1M3.2 9v10h15.2L22 10H7l-3.8 9');
  const floppy=p('M4 3h13l4 4v14H3V3zM7 3v7h10V3M7 21v-7h10v7');
  const disc=c(12,12,8.6)+c(12,12,2.1)+p('M7 5.8a8 8 0 0 1 10 0M7 18.2a8 8 0 0 0 10 0');
  const monitor=r(3.2,4,17.6,12.8,2.2)+p('M12 16.8V21M8 21h8');
  const reset=p('M3 10a9 9 0 1 1 2 8M3 10V4M3 10h6');
  const drawings={
    'qt-file':document, 'qt-file-link':document+badge('next'),
    'qt-folder-closed':folder, 'qt-folder-open':openFolder,
    'qt-folder-link':folder+badge('next'), 'qt-folder-link-open':openFolder+badge('next'), 'qt-folder-new':folder+badge('add'),
    'qt-computer':monitor, 'qt-desktop':monitor+p('M4 7h16M6.5 13l3-3 2.8 2 2.2-1.5 3 3'),
    'qt-drive-floppy':floppy,
    'qt-drive-hard':r(3.7,3.5,16.6,17,2.5)+p('M7.5 7h9M4 14h16')+c(16.7,17.3,.55),
    'qt-drive-cd':disc, 'qt-drive-dvd':disc+c(12,12,5.2),
    'qt-drive-network':r(4,3,16,11,2.2)+p('M7 7h10M12 14v4M5 21v-3h14v3')+c(12,20.5,.6),
    'qt-home':p('M3 11l9-8 9 8M5 9v12h14V9M10 21v-7h4v7'),
    'qt-title-menu':r(3.5,4,17,16,2)+p('M7 8h10M7 12h10M7 16h6'),
    'qt-title-minimize':l(5,15,19,15), 'qt-title-maximize':r(4.8,4.8,14.4,14.4,1.8),
    'qt-title-restore':r(4,8,12,12,1.5)+p('M8 6V4h12v12h-2'),
    'qt-title-shade':p('M5 17l7-7 7 7M5 6h14'), 'qt-title-unshade':p('M5 10l7 7 7-7M5 6h14'),
    'qt-toolbar-extension-horizontal':p('M5 7l5 5-5 5M13 7l5 5-5 5'),
    'qt-toolbar-extension-vertical':p('M7 5l5 5 5-5M7 13l5 5 5-5'),
    'qt-dialog-start':p('M5 5v14M19 5l-9 7 9 7'), 'qt-dialog-end':p('M19 5v14M5 5l9 7-9 7'),
    'qt-view-details':r(3,4,18,16,2)+p('M3 9h18M9 9v11M13 13h5M13 17h5'),
    'qt-view-contents':r(3.5,4.5,6,6,1.2)+p('M13 6h7M13 10h7M4 15h16M4 19h13'),
    'qt-view-list':c(4.5,6,.55)+c(4.5,12,.55)+c(4.5,18,.55)+p('M9 6h11M9 12h11M9 18h11'),
    'qt-dialog-reset':reset, 'qt-restore-defaults':reset+c(12,12,2.2),
    'qt-media-pause':p('M8 5v14M16 5v14'),
    'qt-media-skip-forward':p('M5 4l12 8-12 8zM19 4v16'),
    'qt-media-skip-backward':p('M19 4L7 12l12 8zM5 4v16'),
    'qt-media-seek-forward':p('M3 5l9 7-9 7zM12 5l9 7-9 7z'),
    'qt-media-seek-backward':p('M21 5l-9 7 9 7zM12 5l-9 7 9 7z'),
    'qt-dialog-yes-all':p('M2.5 12L6 15.5 13.5 8M10 14l3.5 3.5 8-8'),
    'qt-dialog-no-all':p('M3 5l9 9M12 5l-9 9M12 12l9 9M21 12l-9 9'),
    'qt-dialog-save-all':p('M4 17H2V2h14')+r(7,7,14,14,1)+p('M10 7v6h8V7M11 21v-5h6v5'),
    'qt-dialog-abort':p('M8 3h8l5 5v8l-5 5H8l-5-5V8z')+cross,
    'qt-dialog-ignore':p('M4 16c0-4 4-8 8-8h8M16 4l4 4-4 4M4 20v-1')
  };
  return Object.prototype.hasOwnProperty.call(drawings,name)?drawings[name]:null;
}

function artwork(filename) {
  const name = path.posix.basename(filename, '.svg');
  const standard=standardArtwork(name);
  if(standard!==null)return standard;
  const statusDrawing = semanticArtwork(filename);
  if (statusDrawing) return statusDrawing;
  if (filename.startsWith('emoticons/')) return face(name);
  if (name === 'settings') return gear;
  if (name === 'capture') return mic;
  if (name === 'activate_microphone') return mic + badge('check');
  if (name === 'volume' || name === 'playback') return speaker;
  if (name === '3d_sound') return cube;
  if (name === '3d_sound_me') return cube + badge('dot');
  if (name === '3d_sound_user') return cube + badge('user');
  if (name === 'music') return music;
  if (name === 'soundpack' || name === 'sound-pack') return folder + badge('wave');
  if (name === 'notifications') return bell;
  if (name === 'connect') return p('M8 2V7M16 2V7M6 7H18V10A6 6 0 0 1 6 10ZM12 16V22');
  if (name === 'disconnect') return p('M8 2V7M16 2V7M6 7H18V10A6 6 0 0 1 6 10ZM12 16V22') + slash;
  if (name === 'quit') return p('M10 4H4V20H10M9 12H21M16 7L21 12L16 17');
  if (name === 'player_chat') return user + badge('wave');
  if (name === 'away') return user + p('M17 3A4 4 0 0 0 22 8A4 4 0 1 1 17 3Z');
  if (name === 'on_whisperlist') return user + badge('check');
  if (name === 'is_talker') return mic + subscriptionBadge(true);
  if (name === 'user-account' || name === 'identity_manager') return user + c(12, 12, 10);
  if (name === 'identity_default') return user + badge('star');
  if (name === 'identity_export') return user + badge('next');
  if (name === 'identity_import') return user + badge('add');
  if (name === 'add_friend') return user + badge('add');
  if (name === 'remove_friend') return user + badge('remove');
  if (name === 'add_foe') return user + badge('close');
  if (name === 'remove_foe') return user + badge('check');
  if (name === 'invite_buddy') return users + badge('add');
  if (name === 'edit_friend_foe_status' || name === 'contact') return users + badge('pen');
  if (name === 'change_nickname') return user + badge('pen');
  if (name === 'delete_avatar') return r(3, 3, 18, 18, 4) + user + badge('remove');
  if (name === 'upload_avatar') return r(3, 3, 18, 18, 4) + user + badge('add');
  if (name === 'ban_client') return user + badge('close') + slash;
  if (name === 'ban_list') return document + badge('close');
  if (name === 'client_show') return user + badge('dot');
  if (name === 'client_hide') return user + slash;
  if (name === 'move_client_to_own_channel') return user + badge('next');
  if (name === 'server_green') return server;
  if (name === 'server_log') return server + badge('pen');
  if (name === 'server_query') return server + p('M7 6L9 7L7 8M11 8H14');
  if (name === 'virtualserver_edit') return server + badge('pen', 18, 7);
  if (name === 'kick_server') return server + badge('next');
  if (name === 'hoster_button') return globe + badge('star');
  if (name.startsWith('channel_')) {
    const details = name.slice(8);
    if (details === 'collapse_all') return p('M5 4L12 10L19 4M5 14L12 20L19 14');
    if (details === 'expand_all') return p('M5 10L12 4L19 10M5 20L12 14L19 20');
    if (details === 'commander') return channel + badge('star');
    if (details === 'create') return channel + badge('add');
    if (details === 'create_sub') return channel + p('M2 18V22H7') + badge('add');
    if (details === 'delete') return channel + badge('remove');
    if (details === 'edit') return channel + badge('pen');
    if (details === 'private') return channel + badge('lock');
    if (details === 'default') return channel + badge('star');
    if (details === 'chat') return channel + badge('wave');
    if (details === 'groups') return channel + badge('user');
    if (details === 'switch') return channel + badge('next');
    let body = channel;
    // 三种原生频道状态保留各自资源，不依赖颜色区别。
    if (details.startsWith('yellow')) body += p('M16 8V12M17 9V11');
    if (details.startsWith('red')) body += p('M15 8L18 11M18 8L15 11');
    if (details.includes('unsubscribed')) return body + subscriptionBadge(false);
    if (details.includes('subscribed')) return body + subscriptionBadge(true);
    if (details === 'green' || details === 'yellow' || details === 'red') return body;
  }
  if (name === 'kick_channel') return channel + badge('next');
  if (name === 'moderated') return channel + badge('lock', 18, 7);
  if (name.startsWith('subscribe') || name.startsWith('unsubscribe')) {
    const removing = name.startsWith('unsubscribe');
    let body = channel;
    if (name.includes('family')) body += p('M2 17V22H7');
    if (name.includes('all')) body = p('M3 3H15V7M3 3V15H7') + channel;
    return body + subscriptionBadge(!removing);
  }
  if (name.startsWith('bookmark')) {
    if (name === 'bookmark_add_folder') return folder + badge('add');
    if (name === 'bookmark_add') return bookmark + badge('add');
    if (name === 'bookmark_remove') return bookmark + badge('remove');
    if (name === 'bookmark_duplicate') return p('M3 17V2H15') + bookmark;
    return bookmark;
  }
  if (name === 'default_for_all_bookmarks') return bookmark + badge('check');
  if (name.startsWith('permission_')) {
    if (name === 'permission_client') return shield + '<g transform="translate(6.6 4.9) scale(.45)" stroke-width="2.2">'+mic+'</g>';
    if (name === 'permission_channel') return channel + badge('key');
    if (name === 'permission_server_groups') return shield + p('M8 8.5H16M8 12.5H16M8 16.5H13');
    return shield + c(12,10.1,1.8) + p('M12 11.9V16');
  }
  if (name.startsWith('group_')) {
    const id = Number(name.slice(6));
    const markers = {100:c(12,11,1),200:c(9,11,1)+c(15,11,1),300:c(8,11,0.8)+c(12,11,0.8)+c(16,11,0.8),500:p('M8 10H16M8 14H16'),600:p('M8 13L11 16L17 9')};
    if (!markers[id]) throw new Error(`未知组图标编号：${id}`);
    return shield + markers[id];
  }
  if (name === 'security') return shield + p('M8 12L11 15L17 9');
  if (name === 'token' || name === 'temp_server_password') return key;
  if (name === 'token_use') return key + badge('check');
  if (name === 'temp_server_password_add') return key + badge('add');
  if (name.startsWith('talk_power_')) {
    let symbol = 'add';
    if (name.includes('cancel') || name.includes('revoke')) symbol = 'remove';
    else if (name.includes('next')) symbol = 'next';
    else if (name.includes('grant')) symbol = 'check';
    let body = p('M8 12V5A1.5 1.5 0 0 1 11 5V10M11 6A1.5 1.5 0 0 1 14 6V10M14 8A1.5 1.5 0 0 1 17 8V14M8 8A1.5 1.5 0 0 0 5 8V14C5 19 8 21 12 21C16 21 18 18 18 14V12');
    if (name.includes('all')) body += p('M2 17L4 20M2 13V14');
    return body + badge(symbol);
  }
  if (name.startsWith('ping_')) {
    if (name === 'ping_disconnected') return p('M4 18V20M9 14V20M14 10V20M19 6V20') + slash;
    if (name === 'ping_calculating') return c(12, 12, 8) + p('M12 6V12L16 14');
    const amount = Number(name.slice(5));
    if (amount < 1 || amount > 4) throw new Error('信号级别超出范围。');
    return [4,9,14,19].map((x,index) => `<path d="M${x} ${18-index*4}V20"${index >= amount ? ' opacity="0.22"' : ''}/>`).join('');
  }
  if (name === 'recording_start') return c(12,12,8.8) + c(12,12,4.85,'fill="#B87A7C" stroke="none"');
  if (name === 'recording_stop') return c(12,12,8.8) + '<rect x="7.7" y="7.7" width="8.6" height="8.6" rx="1.1" fill="#B87A7C" stroke="none"/>';
  if (name === 'play') return p('M7 3L21 12L7 21Z');
  if (name === 'stop') return r(5, 5, 14, 14, 2);
  if (name === 'add') return plus;
  if (name === 'apply' || name === 'default') return check;
  if (name === 'close_button' || name === 'tab_close_button' || name === 'search_clear' || name === 'filter_clear') return cross;
  if (name === 'search_hide') return magnifier + slash;
  if (name === 'delete') return p('M4 6H20M9 6V3H15V6M6 6L7 21H17L18 6M10 10V17M14 10V17');
  if (name === 'up' || name === 'qstyle-up') return arrowUp;
  if (name === 'down' || name === 'qstyle-down') return arrowDown;
  if (name === 'qstyle-left') return arrowLeft;
  if (name === 'qstyle-right') return arrowRight;
  if (name === 'qstyle-extension') return p('M5 7L10 12L5 17M13 7L18 12L13 17');
  if (name === 'download') return arrowDown + p('M4 17V21H20V17');
  if (name === 'upload') return arrowUp + p('M4 17V21H20V17');
  if (name === 'copy') return r(7, 7, 14, 14, 2) + p('M17 3H5A2 2 0 0 0 3 5V17');
  if (name === 'copy_url') return link + badge('add');
  if (name === 'edit') return pen;
  if (name === 'find') return magnifier;
  if (name === 'folder') return folder;
  if (name === 'folder_up') return folder + badge('next');
  if (name === 'selectfolder') return folder + badge('check');
  if (name === 'add_folder') return folder + badge('add');
  if (name === 'file_home') return p('M3 11L12 3L21 11M6 9V21H18V9M10 21V14H14V21');
  if (name === 'file_refresh') return document + badge('check');
  if (name === 'filetransfer') return folder + p('M7 11H16M13 8L16 11L13 14M17 17H8M11 14L8 17L11 20');
  if (name === 'changelog' || name === 'complaint_list') return document + (name === 'complaint_list' ? badge('dot') : '');
  if (name === 'info' || name === 'about' || name === 'qstyle-information') return info;
  if (name === 'qstyle-question') return c(12, 12, 9) + p('M9 8A3 3 0 0 1 15 8C15 10 12 10 12 13M12 17V17.2');
  if (name === 'warning' || name === 'qstyle-warning') return warning;
  if (name === 'error' || name === 'qstyle-critical' || name === 'warning_error') return c(12, 12, 9) + cross;
  if (name === 'warning_external_link') return warning + badge('next');
  if (name === 'broken_image') return r(3, 3, 18, 18, 2) + c(8, 8, 1.3) + p('M4 18L10 12L14 16L18 12L21 15M13 3L11 8L14 11');
  if (name === 'loading_image') return c(12, 12, 8, 'stroke-dasharray="3 4"') + l(12, 8, 12, 12);
  if (name === 'refresh' || name === 'reload' || name === 'sync-icon') return refresh;
  if (name === 'check_update') return refresh + badge('check');
  if (name === 'sync-enable') return user + badge('check');
  if (name === 'sync-disable') return user + badge('remove');
  if (name === 'conflict-icon') return user + badge('close');
  if (name === 'register') return user + badge('lock');
  if (name === 'messages') return envelope;
  if (name === 'new_chat') return chat + badge('add');
  if (name === 'message_info') return chat + badge('dot');
  if (name === 'message_incoming') return envelope + badge('next', 18, 18);
  if (name === 'message_outgoing') return envelope + `<g transform="rotate(180 18 18)">${badge('next')}</g>`;
  if (name === 'offline_messages') return tray + badge('dot');
  if (name === 'send') return p('M3 3L22 12L3 21L7 12ZM7 12H22');
  if (name === 'send_complaint') return chat + badge('close');
  if (name === 'poke') return p('M9 13V5A2 2 0 0 1 13 5V11M13 9A2 2 0 0 1 17 9V12M17 11A2 2 0 0 1 21 11V15C21 19 18 21 14 21H10L4 15A2 2 0 0 1 7 12L9 14');
  if (name === 'present') return r(3, 8, 18, 4, 1) + r(5, 12, 14, 9, 1) + p('M12 8V21M12 8C4 9 5 1 9 4ZM12 8C20 9 19 1 15 4Z');
  if (name === 'emoticon') return face('smile');
  if (name === 'whisper' || name === 'whisperlists') return p('M7 17V9A5 5 0 0 1 17 9C17 12 12 12 12 16V18M7 17A4 4 0 0 0 15 17') + p('M19 8Q23 11 19 14');
  if (name === 'toggle_whisper') return p('M7 17V9A5 5 0 0 1 17 9C17 12 12 12 12 16V18M7 17A4 4 0 0 0 15 17') + slash;
  if (name === 'toggle_server_query_clients') return server + badge('user');
  if (name === 'phoneticsnickname') return user + p('M18 6Q22 9 18 12M20 3Q26 9 20 15');
  if (name === 'weblist' || name === 'browse-addon-online') return globe;
  if (name === 'urlcatcher') return link;
  if (name === 'hotkeys') return keyboard;
  if (name === 'guisetup') return sliders;
  if (name === 'plugins') return p('M5 7H9V5A3 3 0 0 1 15 5V7H19V11H17A3 3 0 0 0 17 17H19V21H5V17H7A3 3 0 0 0 7 11H5Z');
  if (name === 'addon' || name === 'addon-collection') return cube + (name === 'addon-collection' ? badge('add') : '');
  if (name === 'icon-pack' || name === 'iconsview' || name === 'iconviewer') return grid() + (name === 'iconviewer' ? badge('dot') : '');
  if (name === 'listview') return p('M8 5H21M8 12H21M8 19H21M3 5H3.3M3 12H3.3M3 19H3.3');
  if (name === 'sort_by_name') return p('M5 3V21M2 18L5 21L8 18M12 8L15 3L18 8M13 6H17M12 14H18L12 21H18');
  if (name === 'switch_advanced') return sliders + badge('add');
  if (name === 'switch_standard') return sliders + badge('remove');
  if (name === 'translation') return p('M2 5H14M8 2V5M4 5C4 12 11 15 13 16M12 5C12 10 7 15 3 17M13 21L17 10L22 21M14.5 18H20.5');
  if (name === 'theme') return p('M12 3C7 3 3 6.5 3 12C3 17 7 21 12 21C16 21 11 17 15 16H18C23 16 21 3 12 3Z') + c(8, 8, 0.7) + c(13, 6.5, 0.7) + c(17, 9, 0.7);
  if (name === 'favorite') return heart;
  if (name === 'clear') return cross;
  if (name === 'select_all') return r(3, 3, 18, 18, 2) + check;
  if (name === 'download_avatar') return user + badge('next');
  if (name === 'textformat') return p('M4 6V3H20V6M12 3V21M8 21H16');
  if (name === 'textformat_bold') return p('M7 3V21H13A5 5 0 0 0 13 11H7M7 3H13A4 4 0 0 1 13 11');
  if (name === 'textformat_italic') return p('M10 3H20M4 21H14M16 3L8 21');
  if (name === 'textformat_underline') return p('M6 3V11A6 6 0 0 0 18 11V3M4 21H20');
  if (name === 'textformat_foreground') return p('M5 17L12 3L19 17M8 12H16M4 21H20');
  if (name === 'qstyle-save') return p('M4 3H17L21 7V21H3V3ZM7 3V10H17V3M7 21V14H17V21');
  throw new Error(`尚未定义原创图标：${filename}`);
}

function svg(filename, color) {
  const drawing = artwork(filename);
  // 交互态只改变普通操作图标；真实语义状态在四个模式中保持已确认配色。
  const stroke = SEMANTIC_STATUS[filename] ? '#6E6E73' : color;
  const size = SEMANTIC_STATUS[filename] ? 16 : 24;
  return '<?xml version="1.0" encoding="UTF-8"?>\n' +
    '<!-- 独立浅色界面图标；采用统一细线和圆端点，保留原生状态语义。 -->\n' +
    `<svg xmlns="http://www.w3.org/2000/svg" width="${size}" height="${size}" viewBox="0 0 ${size} ${size}"><g fill="none" stroke="${stroke}" stroke-width="1" stroke-linecap="round" stroke-linejoin="round">${drawing}</g></svg>\n`;
}

function applicationSvg(side=512) {
  // 原创叠层对话与三根声波标记，仅用 Qt SVG 支持的渐变和路径，不使用滤镜。
  return '<?xml version="1.0" encoding="UTF-8"?>\n<svg xmlns="http://www.w3.org/2000/svg" width="'+side+'" height="'+side+'" viewBox="0 0 512 512"><defs><linearGradient id="tile" x1=".1" y1="0" x2=".85" y2="1"><stop offset="0" stop-color="#F2F8FD"/><stop offset=".52" stop-color="#DDECF6"/><stop offset="1" stop-color="#AFCBE0"/></linearGradient><linearGradient id="glass" x1="0" y1="0" x2=".3" y2="1"><stop offset="0" stop-color="#FFFFFF" stop-opacity=".94"/><stop offset="1" stop-color="#EDF6FC" stop-opacity=".74"/></linearGradient><linearGradient id="voice" x1="0" y1="0" x2=".8" y2="1"><stop offset="0" stop-color="#86AAC4"/><stop offset="1" stop-color="#5C819D"/></linearGradient></defs><rect x="24" y="24" width="464" height="464" rx="112" fill="url(#tile)"/><path d="M164 119h211a46 46 0 0 1 46 46v155a46 46 0 0 1-46 46h-25l-55 39v-39H164a46 46 0 0 1-46-46V165a46 46 0 0 1 46-46z" fill="#91B6D0" fill-opacity=".24"/><path d="M133 106h214a48 48 0 0 1 48 48v154a48 48 0 0 1-48 48H213l-64 49v-49h-16a48 48 0 0 1-48-48V154a48 48 0 0 1 48-48z" fill="url(#glass)"/><g fill="none" stroke="url(#voice)" stroke-width="22" stroke-linecap="round" stroke-linejoin="round"><path d="M190 216v64M240 183v130M290 216v64" stroke-width="24"/></g></svg>\n';
}
function writeApplicationIcons(renderer, pluginDirectory) {
  const directory=path.join(__dirname,'app-icon');fs.mkdirSync(directory,{recursive:true});
  const source=path.join(directory,'client.svg');fs.writeFileSync(source,applicationSvg(512),'utf8');
  const result=spawnSync(renderer,[__dirname,pluginDirectory,'--app',source,directory],{encoding:'utf8',windowsHide:true,maxBuffer:1024*1024});
  if(result.error||result.status!==0)throw new Error('应用图标矢量渲染失败：'+(result.error?result.error.message:result.stderr||result.status));
  const rendered=JSON.parse(result.stdout);if(rendered.qtVersion!=='5.15.2'||rendered.images.length!==10)throw new Error('应用图标尺寸或 Qt 版本不符。');
  const images=rendered.images.map(item=>{const buffer=fs.readFileSync(path.join(directory,item.file));if(!item.transparentCorner||buffer.readUInt32BE(16)!==item.size||buffer.readUInt32BE(20)!==item.size)throw new Error('应用图标像素尺寸或透明角错误：'+item.file);return {...item,sha256:crypto.createHash('sha256').update(buffer).digest('hex')};});
  const entries=images.filter(item=>item.size<=256);const header=Buffer.alloc(6+16*entries.length);header.writeUInt16LE(1,2);header.writeUInt16LE(entries.length,4);let offset=header.length;const payload=[];
  for(let i=0;i<entries.length;i++){const item=entries[i],png=fs.readFileSync(path.join(directory,item.file)),position=6+i*16;header[position]=item.size===256?0:item.size;header[position+1]=header[position];header.writeUInt16LE(1,position+4);header.writeUInt16LE(32,position+6);header.writeUInt32LE(png.length,position+8);header.writeUInt32LE(offset,position+12);payload.push(png);offset+=png.length;}
  const icon=Buffer.concat([header,...payload]);fs.writeFileSync(path.join(directory,'client.ico'),icon);
  return {source:'app-icon/client.svg',icon:'app-icon/client.ico',icoSizes:entries.map(item=>item.size),images,renderer:'Qt 5.15.2 SVG',sourceOnly512:true,sha256:crypto.createHash('sha256').update(icon).digest('hex')};
}

function writeControls() {
  const directory = path.join(__dirname, 'controls');
  const wrap = (side, body, color = PALETTE.normal, width = 1) => '<svg xmlns="http://www.w3.org/2000/svg" width="'+side+'" height="'+side+'" viewBox="0 0 '+side+' '+side+'"><g fill="none" stroke="'+color+'" stroke-width="'+width+'" stroke-linecap="round" stroke-linejoin="round">'+body+'</g></svg>\n';
  const files = [];
  const collect = parent => { for (const entry of fs.readdirSync(parent, {withFileTypes:true})) { const full=path.join(parent,entry.name);if(entry.isDirectory())collect(full);else if(entry.name.endsWith('.svg'))files.push(full); } };
  collect(directory);
  for (const target of files) {
    const filename = path.basename(target), relative = path.relative(directory,target).replace(/\\/g,'/');
    if(filename==='app.svg'){fs.writeFileSync(target,applicationSvg(24),'utf8');continue;}
    const disabled = relative.includes('disabled');
    const hover = relative.includes('hover');
    const selected = relative.includes('selected');
    const ink = disabled ? PALETTE.disabled : hover ? PALETTE.hover : selected ? PALETTE.selected : PALETTE.normal;
    let body = '', side = 16, width = 1, color = ink;
    if (filename.startsWith('arrow-')) {
      side = 12; width = 1;
      const direction = filename.split('-')[1].split('.')[0];
      const paths = {down:'M3 4.5L6 7.5L9 4.5',up:'M3 7.5L6 4.5L9 7.5',left:'M7.5 3L4.5 6L7.5 9',right:'M4.5 3L7.5 6L4.5 9'};
      body = '<path d="'+paths[direction]+'"/>';
    } else if (filename.startsWith('caption-')) {
      color = PALETTE.normal; width = 1;
      const shapes = {'caption-minimize.svg':'<path d="M3.7 8H12.3"/>','caption-close.svg':'<path d="M4.5 4.5L11.5 11.5M11.5 4.5L4.5 11.5"/>','caption-maximize.svg':'<rect x="4.1" y="4.1" width="7.8" height="7.8" rx="1.7"/>','caption-restore.svg':'<path d="M6.1 4.1V3.8a1.1 1.1 0 0 1 1.1-1.1h4.9a1.1 1.1 0 0 1 1.1 1.1v4.9a1.1 1.1 0 0 1-1.1 1.1h-.3"/><rect x="3" y="6" width="7" height="7" rx="1.5"/>'};body = shapes[filename];
    } else if (filename.startsWith('checkbox-')) {
      width = 1;
      const checked = filename.startsWith('checkbox-on'), mixed = filename.startsWith('checkbox-mixed');
      const tint = disabled ? PALETTE.disabled : PALETTE.selected;
      body = '<rect x="2" y="2" width="12" height="12" rx="3.1" fill="'+(checked||mixed?tint:'#FAFBFC')+'" fill-opacity="'+(disabled?'.22':checked||mixed?'1':'.45')+'" stroke="'+(checked||mixed?tint:ink)+'"/>';
      if (checked) body += '<path d="M4.7 8.2L7 10.4L11.5 5.9" stroke="'+(disabled?PALETTE.disabled:'#FFFFFF')+'" stroke-width="1"/>';
      if (mixed) body += '<path d="M4.7 8H11.3" stroke="'+(disabled?PALETTE.disabled:'#FFFFFF')+'" stroke-width="1"/>';
    } else if (filename.startsWith('radio-')) {
      width = 1;
      const checked = filename.startsWith('radio-on'), tint = disabled ? PALETTE.disabled : PALETTE.selected;
      body = '<circle cx="8" cy="8" r="5.7" fill="#FAFBFC" fill-opacity=".32" stroke="'+(checked?tint:ink)+'"/>';
      if (checked) body += '<circle cx="8" cy="8" r="2.8" stroke="none" fill="'+tint+'" fill-opacity="'+(disabled?'.5':'1')+'"/>';
    } else if (filename.startsWith('menu-check')) {
      side = 12; width = 1;body = '<path d="M2.5 6.2L4.8 8.4L9.5 3.6"/>';
    } else if (filename === 'close.svg') {
      side = 12; width = 1;body = '<path d="M3.3 3.3L8.7 8.7M8.7 3.3L3.3 8.7"/>';
    } else if (filename === 'avatar-placeholder.svg') {
      side = 24; width = 1;body = '<circle cx="12" cy="12" r="10.9" fill="#FAFBFC" fill-opacity=".5" stroke="#8E8E93" stroke-opacity=".36"/><circle cx="12" cy="8.6" r="3.1"/><path d="M6.3 18.8v-.7a5.7 5.7 0 0 1 11.4 0v.7"/>';
    } else if (filename === 'app.svg') {
      side = 24;body = '<rect x="2.5" y="2.5" width="19" height="19" rx="6.2" fill="'+ink+'" fill-opacity=".08" stroke="none"/><path d="M6.8 10v4M10.3 7.2v9.6M13.7 8.8v6.4M17.2 10v4" stroke="'+ink+'" stroke-width="1"/>';
    } else if (filename === 'toolbar-grip.svg') {
      body = [4,8,12].map(y=>'<circle cx="6" cy="'+y+'" r=".65" fill="'+ink+'" stroke="none"/><circle cx="10" cy="'+y+'" r=".65" fill="'+ink+'" stroke="none"/>').join('');
    } else throw new Error('未定义的控件矢量资源：'+filename);
    if(filename==='app.svg'&&relative!==filename)body=body.replace(/#7F9EB5/g,ink);
    fs.writeFileSync(target, wrap(side, body, color, width), 'utf8');
  }
}

function normalizeControls(directory) {
  for (const entry of fs.readdirSync(directory, {withFileTypes: true})) {
    const filename = path.join(directory, entry.name);
    if (entry.isDirectory()) normalizeControls(filename);
    else if (entry.name.endsWith('.svg')) {
      const original = fs.readFileSync(filename, 'utf8');
      const viewBox = original.match(/viewBox="0 0 ([\d.]+) ([\d.]+)"/);
      if (!viewBox) throw new Error(`控件矢量图缺少逻辑画布：${filename}`);
      if (!/<svg[^>]*\swidth=/.test(original)) {
        fs.writeFileSync(filename, original.replace('<svg ', `<svg width="${viewBox[1]}" height="${viewBox[2]}" `), 'utf8');
      }
    }
  }
}

function renderRasters(renderer, pluginDirectory) {
  normalizeControls(path.join(__dirname, 'controls'));
  const result = spawnSync(renderer, [__dirname, pluginDirectory], {encoding: 'utf8', windowsHide: true, maxBuffer: 4 * 1024 * 1024});
  if (result.error || result.status !== 0) throw new Error(`高清图标渲染失败：${result.error ? result.error.message : result.stderr || result.status}`);
  const rendered = JSON.parse(result.stdout);
  if (rendered.qtVersion !== '5.15.2') throw new Error('高清图标必须使用与客户端一致的 Qt 5.15.2 渲染。');
  const resources = rendered.resources.sort((a, b) => a.svg.localeCompare(b.svg, 'en'));
  for (const resource of resources) {
    const data = fs.readFileSync(path.join(__dirname, ...resource.png.split('/')));
    if (data.toString('hex', 0, 8) !== '89504e470d0a1a0a' || data.readUInt32BE(16) !== resource.logicalSize[0] * 2 || data.readUInt32BE(20) !== resource.logicalSize[1] * 2 || !resource.transparentBackground) {
      throw new Error(`高清位图尺寸验证失败：${resource.png}`);
    }
    resource.sha256 = crypto.createHash('sha256').update(data).digest('hex');
  }
  const manifest = {formatVersion: 1, renderer: 'Qt 5.15.2 SVG', devicePixelRatio: 2, vectorPreferred: true, resources};
  fs.writeFileSync(path.join(__dirname, 'raster-manifest.json'), JSON.stringify(manifest, null, 2) + '\n', 'utf8');
  return manifest;
}

const CRC_TABLE = Array.from({length: 256}, (_, index) => {
  let value = index;
  for (let i = 0; i < 8; i++) value = (value & 1) ? 0xedb88320 ^ (value >>> 1) : value >>> 1;
  return value >>> 0;
});

function crc32(buffer) {
  let value = 0xffffffff;
  for (const byte of buffer) value = CRC_TABLE[(value ^ byte) & 255] ^ (value >>> 8);
  return (value ^ 0xffffffff) >>> 0;
}

// 固定时间戳与条目次序，构建相同资源时生成完全一致的原生 ZIP。
function zip(files) {
  const parts = [];
  const centralParts = [];
  let offset = 0;
  for (const [filename, data] of files.sort((a, b) => a[0].localeCompare(b[0], 'en'))) {
    const name = Buffer.from(filename, 'utf8');
    const compressed = zlib.deflateRawSync(data, {level: 9});
    const crc = crc32(data);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034b50, 0);
    local.writeUInt16LE(20, 4);
    local.writeUInt16LE(0x800, 6);
    local.writeUInt16LE(8, 8);
    local.writeUInt16LE(0x21, 12);
    local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(compressed.length, 18);
    local.writeUInt32LE(data.length, 22);
    local.writeUInt16LE(name.length, 26);
    parts.push(local, name, compressed);
    const central = Buffer.alloc(46);
    central.writeUInt32LE(0x02014b50, 0);
    central.writeUInt16LE(20, 4);
    central.writeUInt16LE(20, 6);
    central.writeUInt16LE(0x800, 8);
    central.writeUInt16LE(8, 10);
    central.writeUInt16LE(0x21, 14);
    central.writeUInt32LE(crc, 16);
    central.writeUInt32LE(compressed.length, 20);
    central.writeUInt32LE(data.length, 24);
    central.writeUInt16LE(name.length, 28);
    central.writeUInt32LE(offset, 42);
    centralParts.push(central, name);
    offset += local.length + name.length + compressed.length;
  }
  const central = Buffer.concat(centralParts);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0);
  end.writeUInt16LE(files.length, 8);
  end.writeUInt16LE(files.length, 10);
  end.writeUInt32LE(central.length, 12);
  end.writeUInt32LE(offset, 16);
  return Buffer.concat([...parts, central, end]);
}

function main() {
  const argument = name => process.argv[process.argv.indexOf(name) + 1];
  const renderer = process.argv.includes('--renderer') ? argument('--renderer') : '';
  const pluginDirectory = process.argv.includes('--plugins') ? argument('--plugins') : '';
  if (!renderer || !pluginDirectory) throw new Error('请执行 Build-Icons.ps1，同时生成 SVG 与两倍高清 PNG。');
  writeControls();
  const sourcePath = path.join(ROOT, 'icon-map.json');
  const source = JSON.parse(fs.readFileSync(sourcePath, 'utf8').replace(/^\uFEFF/, ''));
  const mappings = {...source.mappings};
  if (Object.keys(mappings).length !== 213) throw new Error('原生图标语义映射不是预期的 213 项。');
  // 原包将退出、清除搜索等动作共用删除图标；单独拆分视觉资源，动作键保持不变。
  Object.assign(mappings, {QUIT: 'quit.svg', FILTER_CLEAR: 'filter_clear.svg', SEARCH_CLEAR: 'search_clear.svg', SEARCH_HIDE: 'search_hide.svg'});
  Object.assign(mappings, {
    MSGBOX_QUESTION: 'qstyle-question.svg', MSGBOX_INFORMATION: 'qstyle-information.svg',
    MSGBOX_WARNING: 'qstyle-warning.svg', MSGBOX_CRITICAL: 'qstyle-critical.svg', SAVE: 'qstyle-save.svg',
    ARROW_RIGHT: 'qstyle-right.svg', ARROW_LEFT: 'qstyle-left.svg', ARROW_UP: 'qstyle-up.svg',
    ARROW_DOWN: 'qstyle-down.svg', VERTICAL_EXTENSION_BUTTON: 'qstyle-extension.svg'
  });
  Object.assign(mappings, {ALL_MUTED_VISUAL:'all_muted_visual.svg',ALL_MUTED_LOCAL_VISUAL:'all_muted_local_visual.svg',ALL_MUTED_HARDWARE_VISUAL:'all_muted_hardware_visual.svg'});
  Object.assign(mappings, EXTRA_STANDARD_ICONS);
  const filenames = [...new Set([...source.vectorResources, ...Object.values(mappings)])].sort();
  for (const filename of filenames) {
    if (!/^(?:emoticons\/)?[a-z0-9_-]+\.svg$/.test(filename)) throw new Error(`图标路径不符合约定：${filename}`);
  }
  const files = [];
  const manifest = {
    formatVersion: 1, name: 'MacLightIcons', description: '原创几何细线图标；保留原生语义、状态与自定义服务器图标。',
    nativeMappingCount: 213, mappingCount: Object.keys(mappings).length,
    vectorCount: filenames.length, sizes: [16, 24], viewBoxes: {semanticStatus: [0, 0, 16, 16], general: [0, 0, 24, 24]}, strokeWidth: 1,
    rasterScale: 2, rasterSizes: [32, 48], vectorPreferred: true,
    palette: PALETTE, fallback: false, source: 'icon-map.json', mappings,
    states: {normal: '', hover: 'hover/', selected: 'selected/', disabled: 'disabled/'},
    semanticStatus: {
      preserveSemanticColor: true,
      descriptions: Object.fromEntries(Object.entries(SEMANTIC_STATUS).map(([filename, status]) => [filename, {semanticState: status.state, description: status.description, preserveSemanticColor: true, visualCombinationOnly: !!status.visualCombinationOnly}])),
      permissionOnly: {IS_TALKER: '仅为发言权限标记，不代表用户正在说话；使用麦克风与锐利勾选表示静态发言权限。'},
      playerOffMeaning: '在线，未发言；不表示离线或静音。',
      source: '状态由原客户端决定，皮肤不增加或修改发言与静音判定。'
    }, resources: []
  };
  for (const filename of filenames) {
    const entry = {file: filename, logicalSize: SEMANTIC_STATUS[filename] ? [16, 16] : [24, 24], states: {}};
    if (SEMANTIC_STATUS[filename]) {
      entry.semanticState = SEMANTIC_STATUS[filename].state;
      entry.preserveSemanticColor = true;
      if(SEMANTIC_STATUS[filename].visualCombinationOnly)entry.visualCombinationOnly=true;
    } else if (filename === 'is_talker.svg') {
      entry.semanticState = 'talk-permission';
      entry.preserveSemanticColor = false;
      entry.realtimeSpeaking = false;
    }
    for (const [state, color] of Object.entries(PALETTE)) {
      const relative = state === 'normal' ? filename : `${state}/${filename}`;
      const data = Buffer.from(svg(filename, color), 'utf8');
      const output = path.join(ROOT, ...relative.split('/'));
      fs.mkdirSync(path.dirname(output), {recursive: true});
      fs.writeFileSync(output, data);
      files.push([relative, data]);
      entry.states[state] = {file: relative, sha256: crypto.createHash('sha256').update(data).digest('hex')};
    }
    manifest.resources.push(entry);
  }
  const rasters = renderRasters(renderer, pluginDirectory);
  manifest.applicationIcon=writeApplicationIcons(renderer,pluginDirectory);
  rasters.applicationIcon=manifest.applicationIcon;
  fs.writeFileSync(path.join(__dirname, 'raster-manifest.json'), JSON.stringify(rasters,null,2)+'\n','utf8');
  const rasterIndex = new Map(rasters.resources.map(resource => [resource.svg, resource]));
  for (const entry of manifest.resources) {
    for (const state of Object.values(entry.states)) {
      const raster = rasterIndex.get(`icons/${state.file}`);
      if (!raster) throw new Error(`缺少对应的两倍高清位图：${state.file}`);
      const relative = raster.png.slice('icons/'.length);
      state.raster = {file: relative, logicalSize: raster.logicalSize, pixelSize: raster.pixelSize, devicePixelRatio: 2, sha256: raster.sha256};
      files.push([relative, fs.readFileSync(path.join(ROOT, ...relative.split('/')))]);
    }
  }
  manifest.rasterCount = manifest.resources.length * Object.keys(PALETTE).length;
  const settings = '[info]\n# 原创细线图标；界面尺寸使用 16 或 24 像素。\n\n[options]\n# 所有原生映射均有资源，不回退到旧彩色图标。\nFALLBACK=false\nPLACEHOLDER=1\n\n[gfxfiles]\n' +
    Object.entries(mappings).map(([key, value]) => `${key.padEnd(34)} = ${value}`).join('\n') + '\n';
  fs.writeFileSync(path.join(ROOT, 'settings.ini'), settings, 'utf8');
  files.push(['settings.ini', Buffer.from(settings)]);
  const emoticonDefinitions = source.emoticonDefinitions.replace(/\r?\n/g, '\n');
  fs.mkdirSync(path.join(ROOT, 'emoticons'), {recursive: true});
  fs.writeFileSync(path.join(ROOT, 'emoticons', 'emoticons.txt'), emoticonDefinitions, 'utf8');
  files.push(['emoticons/emoticons.txt', Buffer.from(emoticonDefinitions)]);
  const archive = zip(files);
  const archivePath = path.join(ROOT, 'MacLightIcons.zip');
  fs.writeFileSync(archivePath, archive);
  manifest.archive = {file: 'MacLightIcons.zip', length: archive.length, sha256: crypto.createHash('sha256').update(archive).digest('hex'), entries: files.length};
  fs.writeFileSync(path.join(ROOT, 'icon-manifest.json'), JSON.stringify(manifest, null, 2) + '\n', 'utf8');
  for (const [key, filename] of Object.entries(mappings)) {
    for (const prefix of ['', 'hover/', 'selected/', 'disabled/']) {
      if (!fs.existsSync(path.join(ROOT, ...`${prefix}${filename}`.split('/')))) throw new Error(`缺少图标资源：${key}`);
    }
  }
  const normalDrawings = filenames.filter(name => !name.startsWith('emoticons/')).map(name => artwork(name));
  const uniqueDrawings = new Set(normalDrawings).size;
  if (uniqueDrawings < 150) throw new Error('不同语义图形过少，需要检查是否误用了通用占位图标。');
  console.log(JSON.stringify({result: '图标资源与原生 ZIP 构建成功，全部映射完整。', mappings: manifest.mappingCount, vectors: filenames.length, rasters: rasters.resources.length, states: 4, uniqueDrawings, archive: archivePath, archiveSha256: manifest.archive.sha256}));
}

module.exports = {applicationSvg, artwork, svg, zip, crc32, writeControls, semanticArtwork, semanticStatus: SEMANTIC_STATUS, main};
if (require.main === module) {
  try { main(); } catch (error) { process.stderr.write(`图标构建失败：${error.message}\n`); process.exitCode = 1; }
}
