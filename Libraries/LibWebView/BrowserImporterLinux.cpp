/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ScopeGuard.h>
#include <LibWebView/BrowserImporter.h>

#include <dbus/dbus.h>

namespace WebView {

namespace {

static constexpr auto SECRETS_BUS = "org.freedesktop.secrets";
static constexpr auto SECRETS_PATH = "/org/freedesktop/secrets";
static constexpr auto SECRETS_SERVICE_IFACE = "org.freedesktop.Secret.Service";
static constexpr auto SECRETS_ITEM_IFACE = "org.freedesktop.Secret.Item";
static constexpr int DBUS_TIMEOUT_MS = 3000;

static Optional<ByteString> read_secret_from_item(DBusConnection* conn, char const* session_path, char const* item_path)
{
    DBusMessage* call = dbus_message_new_method_call(SECRETS_BUS, item_path, SECRETS_ITEM_IFACE, "GetSecret");
    if (!call)
        return {};
    ScopeGuard unref_call = [&] { dbus_message_unref(call); };

    DBusMessageIter args;
    dbus_message_iter_init_append(call, &args);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &session_path);

    DBusError error;
    dbus_error_init(&error);
    ScopeGuard free_err = [&] { dbus_error_free(&error); };

    DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, call, DBUS_TIMEOUT_MS, &error);
    if (!reply)
        return {};
    ScopeGuard unref_reply = [&] { dbus_message_unref(reply); };

    // Reply signature is (oayays): struct { session_path, parameters, secret_bytes, content_type }.
    DBusMessageIter iter;
    if (!dbus_message_iter_init(reply, &iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_STRUCT)
        return {};

    DBusMessageIter secret_struct;
    dbus_message_iter_recurse(&iter, &secret_struct);
    // Skip session object path and parameters array.
    if (!dbus_message_iter_next(&secret_struct) || !dbus_message_iter_next(&secret_struct))
        return {};
    if (dbus_message_iter_get_arg_type(&secret_struct) != DBUS_TYPE_ARRAY)
        return {};

    DBusMessageIter value_array;
    dbus_message_iter_recurse(&secret_struct, &value_array);
    if (dbus_message_iter_get_arg_type(&value_array) != DBUS_TYPE_BYTE)
        return {};

    unsigned char const* bytes = nullptr;
    int len = 0;
    dbus_message_iter_get_fixed_array(&value_array, &bytes, &len);
    if (!bytes || len <= 0)
        return {};

    return ByteString { reinterpret_cast<char const*>(bytes), static_cast<size_t>(len) };
}

} // namespace

Optional<ByteString> retrieve_browser_safe_storage_password(StringView storage_key_name)
{
    if (storage_key_name.is_empty())
        return {};

    DBusError error;
    dbus_error_init(&error);
    ScopeGuard free_error = [&] { dbus_error_free(&error); };

    DBusConnection* conn = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
    if (!conn)
        return {};
    ScopeGuard close_conn = [&] {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
    };

    // 1. Open a plain Secret Service session.
    ByteString session_path;
    {
        DBusMessage* call = dbus_message_new_method_call(SECRETS_BUS, SECRETS_PATH, SECRETS_SERVICE_IFACE, "OpenSession");
        if (!call)
            return {};
        ScopeGuard unref_call = [&] { dbus_message_unref(call); };

        DBusMessageIter args;
        dbus_message_iter_init_append(call, &args);
        char const* algorithm = "plain";
        dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &algorithm);
        DBusMessageIter variant;
        dbus_message_iter_open_container(&args, DBUS_TYPE_VARIANT, "s", &variant);
        char const* empty = "";
        dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &empty);
        dbus_message_iter_close_container(&args, &variant);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, call, DBUS_TIMEOUT_MS, &error);
        if (!reply)
            return {};
        ScopeGuard unref_reply = [&] { dbus_message_unref(reply); };

        DBusMessageIter iter;
        if (!dbus_message_iter_init(reply, &iter) || !dbus_message_iter_next(&iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_OBJECT_PATH)
            return {};
        char const* path_cstr = nullptr;
        dbus_message_iter_get_basic(&iter, &path_cstr);
        if (!path_cstr || !*path_cstr)
            return {};
        session_path = path_cstr;
    }

    // 2. SearchItems({"application": storage_key_name}) -> (ao unlocked, ao locked)
    ByteString app_name = storage_key_name;
    Vector<ByteString> unlocked_items;
    {
        DBusMessage* call = dbus_message_new_method_call(SECRETS_BUS, SECRETS_PATH, SECRETS_SERVICE_IFACE, "SearchItems");
        if (!call)
            return {};
        ScopeGuard unref_call = [&] { dbus_message_unref(call); };

        DBusMessageIter args;
        dbus_message_iter_init_append(call, &args);
        DBusMessageIter dict;
        dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{ss}", &dict);
        DBusMessageIter entry;
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        char const* key = "application";
        char const* val = app_name.characters();
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(&dict, &entry);
        dbus_message_iter_close_container(&args, &dict);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, call, DBUS_TIMEOUT_MS, &error);
        if (!reply)
            return {};
        ScopeGuard unref_reply = [&] { dbus_message_unref(reply); };

        DBusMessageIter iter;
        if (!dbus_message_iter_init(reply, &iter) || dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY)
            return {};

        DBusMessageIter array;
        dbus_message_iter_recurse(&iter, &array);
        while (dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_OBJECT_PATH) {
            char const* item_path = nullptr;
            dbus_message_iter_get_basic(&array, &item_path);
            if (item_path && *item_path)
                unlocked_items.append(item_path);
            dbus_message_iter_next(&array);
        }
    }

    for (auto const& item_path : unlocked_items) {
        if (auto secret = read_secret_from_item(conn, session_path.characters(), item_path.characters()); secret.has_value())
            return secret;
    }

    return {};
}

}
