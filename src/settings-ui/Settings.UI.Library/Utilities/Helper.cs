// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

using System;
using System.IO;
using System.IO.Abstractions;
using System.Security.Principal;

namespace Microsoft.PowerToys.Settings.UI.Library.Utilities
{
    /// <summary>
    /// Utilities needed by Peek and its settings model.
    /// </summary>
    public static class Helper
    {
        public static readonly IFileSystem FileSystem = new FileSystem();

        public static string UserLocalAppDataPath { get; set; } = string.Empty;

        public static IFileSystemWatcher GetFileWatcher(string moduleName, string fileName, Action onChangedCallback, IFileSystem fileSystem = null)
        {
            fileSystem ??= FileSystem;

            var path = fileSystem.Path.Combine(LocalApplicationDataFolder(), $"Microsoft\\PowerToys\\{moduleName}");
            if (!fileSystem.Directory.Exists(path))
            {
                fileSystem.Directory.CreateDirectory(path);
            }

            var watcher = fileSystem.FileSystemWatcher.New();
            watcher.Path = path;
            watcher.Filter = fileName;
            watcher.NotifyFilter = NotifyFilters.LastWrite;
            watcher.EnableRaisingEvents = true;
            watcher.Changed += (_, _) => onChangedCallback();

            return watcher;
        }

        public static string LocalApplicationDataFolder()
        {
            var currentUser = WindowsIdentity.GetCurrent();
            var localSystemSid = new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null);

            if (currentUser.User.Equals(localSystemSid) && UserLocalAppDataPath != string.Empty)
            {
                return UserLocalAppDataPath;
            }

            return Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        }

        private static readonly global::PowerToys.Interop.LayoutMapManaged LayoutMap = new global::PowerToys.Interop.LayoutMapManaged();

        public static string GetKeyName(uint key) => LayoutMap.GetKeyName(key);

        public static uint GetKeyValue(string key) => LayoutMap.GetKeyValue(key);
    }
}
