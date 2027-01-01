#pragma once

/* Serial task: the device's half of `dot-host setup`. `arg` is a line without its "CFG:":
 *
 *   wifi_add|<ssid>|<password>   remember a network (both in hex, as they may hold any character)
 *   wifi_join|<ssid>             switch to it now (hex)
 *   claude_tok|<token>           store the token; empty forgets it
 *   token_test                   try the stored token now
 *   wifi_scan                    look for networks in range
 *   NEARBY                       answers CFG:NEARBY|busy, or a line for each network in range or
 *                                saved, CFG:NET|<ssid>|<rssi>|<open|personal|unusable>|<saved>,
 *                                then CFG:NEARBY|<how many>. An rssi of 0 is a saved one not seen
 *   STATUS                       answers CFG:STATUS|<wifi>|<ssid>|<fail>|<failed ssid>|<token>
 *
 * The rest answer CFG:OK|<command> or CFG:ERR|<command> at once, and anything unknown a bare
 * CFG:ERR. Naming the command keeps a late answer from being taken for the next one's; how a join
 * or a test went shows up in STATUS. Secrets are never logged or sent back. */
void setup_link_handle(const char* arg);
