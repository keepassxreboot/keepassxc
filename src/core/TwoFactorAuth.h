/*
 *  Copyright (C) 2026 KeePassXC Team <team@keepassxc.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 or (at your option)
 *  version 3 of the License.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef KEEPASSXC_TWOFACTORAUTH_H
#define KEEPASSXC_TWOFACTORAUTH_H

#include <QByteArray>
#include <QList>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QUuid>

class Database;
class Entry;

/**
 * Parsing and matching of the public TwoFactorAuth (twofactorauth.org, now
 * 2fa.directory) service list. This namespace performs no network access and
 * never transmits database contents; all matching happens locally.
 */
namespace TwoFactorAuth
{
    struct Service
    {
        QString name; // Top-level JSON key, e.g. "GitHub"
        QStringList domains; // Normalized domains (lowercase, no "www.", ACE)
        QString documentation; // Documentation URL, may be empty
        QString exceptionText; // "exceptions.text", falls back to "notes"
        bool supportsSoftwareToken = false; // "tfa" contains "totp" (new) or "software" (legacy)
    };

    struct Match
    {
        Entry* entry = nullptr; // Database entry (ownership is not transferred)
        QUuid entryUuid; // Entry identity; lets a detached match be resolved later
        QString matchedUrl; // URL that produced the match (placeholders resolved)
        int serviceIndex = -1; // Index into the service list
        bool totpConfigured = false; // See hasConfiguredTotp()
    };

    // Detached copy of the per-entry data required for matching. It is
    // produced on the GUI thread so that matching can run on a worker thread
    // without reading the database while the user may be editing it.
    struct EntryData
    {
        QUuid uuid;
        QStringList urls; // Placeholder-resolved URLs
        bool totpConfigured = false;
    };

    // Resolves the canonical registrable domain (public suffix + one label)
    // of a URL host. Core has no QtNetwork dependency, so the public suffix
    // aware implementation is injected by the caller; the GUI passes
    // UrlTools::getBaseDomainFromUrl() (same PSL data as the browser
    // integration). With a null resolver only the exact host is used, with a
    // leading "www." optionally stripped. Domain boundaries are never crossed.
    using HostKeyResolver = QString (*)(const QString& host);

    // Returns an empty list and sets *error (if provided) on malformed data
    QList<Service> parseServiceList(const QByteArray& jsonData, QString* error = nullptr);

    // Matching against all entries of the database. Recycled entries and entries
    // excluded from reports are skipped. Only services that support a software
    // token are considered. Each (entry, service) pair is reported once.
    // Must be called on the thread that owns the database; the asynchronous
    // reports page uses collectEntryData()/matchEntryData() instead.
    QList<Match>
    analyze(const QSharedPointer<Database>& db, const QList<Service>& services, HostKeyResolver resolver = nullptr);

    // Collects the matching-relevant data of all entries into detached plain
    // data (GUI thread only). Reads Entry/Group objects, so it must not run
    // concurrently with edits.
    QList<EntryData> collectEntryData(const QSharedPointer<Database>& db);

    // Matches detached entry data against the service list. Touches no
    // database objects, so it is safe to run on a worker thread. The returned
    // Match objects carry entryUuid but leave entry == nullptr; resolve them
    // against the database on the GUI thread once the result is applied.
    QList<Match>
    matchEntryData(const QList<EntryData>& entries, const QList<Service>& services, HostKeyResolver resolver = nullptr);

    // A TOTP is considered configured when the entry has parseable TOTP
    // settings (otp URL, "TOTP Seed" + "TOTP Settings", or KeePass2 TimeOtp-*)
    // or when the raw "otp" attribute contains anything but whitespace.
    bool hasConfiguredTotp(const Entry* entry);

    QString normalizedHost(const QString& urlString);
    QString normalizedServiceDomain(const QString& rawDomain);

    // Lookup keys for a normalized URL host: the host itself plus, when
    // available, its canonical registrable domain (e.g. login.example.com ->
    // {"login.example.com", "example.com"}). GitHub Pages style hosts
    // (alice.github.io) yield only themselves because github.io is a public
    // suffix, so unrelated tenants never match each other's service domain.
    QStringList lookupKeys(const QString& host, HostKeyResolver resolver = nullptr);
} // namespace TwoFactorAuth

#endif // KEEPASSXC_TWOFACTORAUTH_H
