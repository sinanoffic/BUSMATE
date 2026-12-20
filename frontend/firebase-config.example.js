// Copy this file to frontend/firebase-config.js and fill in your Firebase Web App credentials.
// frontend/firebase-config.js is listed in .gitignore so credentials are never committed.
window.BUSMATE_FIREBASE_CONFIG = {
  apiKey: "YOUR_FIREBASE_WEB_API_KEY",
  authDomain: "YOUR_PROJECT_ID.firebaseapp.com",
  databaseURL: "https://YOUR_PROJECT_ID-default-rtdb.YOUR_REGION.firebasedatabase.app",
  projectId: "YOUR_PROJECT_ID",
  storageBucket: "YOUR_PROJECT_ID.firebasestorage.app",
  messagingSenderId: "YOUR_MESSAGING_SENDER_ID",
  appId: "YOUR_APP_ID"
};

// Optional path overrides (defaults match ESP32 firmware)
window.BUSMATE_DB_PATHS = {
  schedules: "/busReminder/schedules",
  deviceStatus: "/busReminder/deviceStatus",
  manualCommand: "/busReminder/manualCommand",
  manualCommandStatus: "/busReminder/manualCommandStatus"
};
