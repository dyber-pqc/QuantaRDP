// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once

#define IDI_APP 1
#define IDR_LOGO_PNG 2

#define IDD_MAIN 100
#define IDD_GENERAL 101
#define IDD_DISPLAY 102
#define IDD_RESOURCES 103
#define IDD_ADVANCED 104
#define IDD_EXPERIENCE 106
#define IDD_GATEWAY 107
#define IDD_SIGNIN 108

// Main dialog (mstsc layout: banner, collapsed fields or tabs, bottom buttons)
#define IDC_TABS 1000
#define IDC_OPEN 1001
#define IDC_SAVEAS 1002
#define IDC_TOOLS 1007
#define IDC_BANNER 1008
#define IDC_OPTIONS 1009
#define IDC_C_HOST 1011
#define IDC_C_HOSTLABEL 1012
#define IDC_C_USERLABEL 1013
#define IDC_C_USER 1014
#define IDC_C_HINT 1015
#define IDC_SAVE 1016

// System menu (must be multiples of 16 below 0xF000)
#define IDM_ABOUT 0x0010
#define IDM_NETTOOLS 0x0020

// General
#define IDC_HOST 1100
#define IDC_USER 1101
#define IDC_POLICY_INFO 1102

// Display
#define IDC_MULTIMON 1203
#define IDC_DYNRES 1204
#define IDC_RES_SLIDER 1205
#define IDC_RES_LABEL 1206
#define IDC_COLORS 1207

// Local resources
#define IDC_AUDIO 1300
#define IDC_MIC 1301
#define IDC_CLIPBOARD 1302
#define IDC_PRINTERS 1303
#define IDC_SMARTCARDS 1304
#define IDC_DRIVES 1305
#define IDC_KEYBOARD 1306

// Advanced
#define IDC_GW_HOST 1401
#define IDC_PQC 1402
#define IDC_PQC_INFO 1403
#define IDC_EXTRA 1404
#define IDC_OPENLOGS 1405
#define IDC_EXTRA_LABEL 1406
#define IDC_AUTH 1407
#define IDC_GW_SETTINGS 1408
#define IDC_GW_SUMMARY 1409

// Experience
#define IDC_SPEED 1600
#define IDC_EXP_WALLPAPER 1601
#define IDC_EXP_FONTS 1602
#define IDC_EXP_AERO 1603
#define IDC_EXP_DRAG 1604
#define IDC_EXP_ANIMS 1605
#define IDC_EXP_THEMES 1606
#define IDC_EXP_BITMAPCACHE 1607
#define IDC_EXP_RECONNECT 1608

// RD Gateway settings dialog
#define IDC_GW_USE 1700
#define IDC_GW_BYPASS 1701
#define IDC_GW_NONE 1702

// Group icons (filled at runtime)
#define IDC_ICO_LOGON 1800
#define IDC_ICO_CONN 1801
#define IDC_ICO_DISPLAY 1802
#define IDC_ICO_COLORS 1803
#define IDC_ICO_AUDIO 1804
#define IDC_ICO_KEYBOARD 1805
#define IDC_ICO_DEVICES 1806
#define IDC_ICO_PERF 1807
#define IDC_ICO_AUTH 1808
#define IDC_ICO_GW 1809
#define IDC_ICO_PQC 1810
#define IDC_ICO_WEBACCOUNT 1811
#define IDC_ICO_ADMIN 1812

// Sign-in tab
#define IDC_WEBACCOUNT 1900
#define IDC_WEBACCOUNT_INFO 1901
#define IDC_ADMIN_SESSION 1902
#define IDC_RESTRICTED_ADMIN 1903
#define IDC_RUN_AS_ADMIN 1904

// Network tools page (toolspage.cpp): text boxes, console and tools
#define IDC_T_HOST 1500
#define IDC_T_PORTS 1501
#define IDC_T_COUNT 1502
#define IDC_T_TIMEOUT 1503
#define IDC_T_DNSTYPE 1504
#define IDC_T_DNSSERVER 1505
#define IDC_T_OUTPUT 1507
#define IDC_T_DURATION 1513
#define IDC_T_UDPRATE 1514
#define IDC_T_STREAMS 1515
#define IDC_T_BWPORT 1516
// tool buttons (contiguous range)
#define IDC_T_FIRST 1520
#define IDC_T_PING 1520
#define IDC_T_TRACE 1521
#define IDC_T_TCP 1522
#define IDC_T_UDP 1523
#define IDC_T_DNS 1524
#define IDC_T_ROUTE 1525
#define IDC_T_RDP 1526
#define IDC_T_HTTP 1527
#define IDC_T_IPCONFIG 1528
#define IDC_T_CONNECTIONS 1529
#define IDC_T_FULL 1530
#define IDC_T_SPEED 1531
#define IDC_T_BANDWIDTH 1532
#define IDC_T_BWSERVER 1533
#define IDC_T_LAST 1533
