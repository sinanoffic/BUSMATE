'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = __dirname;
const DIST = path.join(ROOT, 'dist');

function readEnv(...names) {
  for (const name of names) {
    const val = process.env[name];
    if (typeof val === 'string' && val.trim().length > 0) {
      return val.trim();
    }
  }
  return '';
}

function buildFirebaseConfig() {
  const apiKey = readEnv('FIREBASE_API_KEY', 'VITE_FIREBASE_API_KEY', 'NEXT_PUBLIC_FIREBASE_API_KEY');
  const databaseURL = readEnv('FIREBASE_DATABASE_URL', 'VITE_FIREBASE_DATABASE_URL', 'NEXT_PUBLIC_FIREBASE_DATABASE_URL');

  if (!apiKey || !databaseURL) {
    return null;
  }

  const projectId = readEnv('FIREBASE_PROJECT_ID', 'VITE_FIREBASE_PROJECT_ID', 'NEXT_PUBLIC_FIREBASE_PROJECT_ID');
  return {
    apiKey,
    authDomain: readEnv('FIREBASE_AUTH_DOMAIN', 'VITE_FIREBASE_AUTH_DOMAIN', 'NEXT_PUBLIC_FIREBASE_AUTH_DOMAIN') ||
      (projectId ? `${projectId}.firebaseapp.com` : ''),
    databaseURL,
    projectId,
    storageBucket: readEnv('FIREBASE_STORAGE_BUCKET', 'VITE_FIREBASE_STORAGE_BUCKET', 'NEXT_PUBLIC_FIREBASE_STORAGE_BUCKET') ||
      (projectId ? `${projectId}.firebasestorage.app` : ''),
    messagingSenderId: readEnv('FIREBASE_MESSAGING_SENDER_ID', 'VITE_FIREBASE_MESSAGING_SENDER_ID', 'NEXT_PUBLIC_FIREBASE_MESSAGING_SENDER_ID'),
    appId: readEnv('FIREBASE_APP_ID', 'VITE_FIREBASE_APP_ID', 'NEXT_PUBLIC_FIREBASE_APP_ID')
  };
}

function buildDbPaths() {
  return {
    schedules: readEnv('BUSMATE_SCHEDULES_PATH') || '/busReminder/schedules',
    deviceStatus: readEnv('BUSMATE_DEVICE_STATUS_PATH') || '/busReminder/deviceStatus',
    manualCommand: readEnv('BUSMATE_MANUAL_COMMAND_PATH') || '/busReminder/manualCommand',
    manualCommandStatus: readEnv('BUSMATE_MANUAL_COMMAND_STATUS_PATH') || '/busReminder/manualCommandStatus'
  };
}

function main() {
  fs.rmSync(DIST, { recursive: true, force: true });
  fs.mkdirSync(DIST, { recursive: true });

  const staticFiles = ['index.html', 'demo.js', 'demo.css'];
  for (const file of staticFiles) {
    const src = path.join(ROOT, file);
    if (fs.existsSync(src)) {
      fs.copyFileSync(src, path.join(DIST, file));
    }
  }

  const firebaseConfig = buildFirebaseConfig();
  const dbPaths = buildDbPaths();

  let configScript = '// Generated at build time from environment variables.\n';
  if (firebaseConfig) {
    configScript += `window.BUSMATE_FIREBASE_CONFIG = ${JSON.stringify(firebaseConfig, null, 2)};\n`;
    configScript += `window.BUSMATE_DB_PATHS = ${JSON.stringify(dbPaths, null, 2)};\n`;
    console.log('[BUSMATE build] Generated dist/firebase-config.js from environment variables.');
  } else {
    configScript += 'window.BUSMATE_FIREBASE_CONFIG = null;\n';
    configScript += `window.BUSMATE_DB_PATHS = ${JSON.stringify(dbPaths, null, 2)};\n`;
    console.warn('[BUSMATE build] WARNING: FIREBASE_API_KEY / FIREBASE_DATABASE_URL not set. Built in Demo Data mode.');
  }

  fs.writeFileSync(path.join(DIST, 'firebase-config.js'), configScript, 'utf8');
  console.log('[BUSMATE build] Output written to frontend/dist/.');
}

main();
