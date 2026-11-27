// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#nullable enable

using System;
using System.IO;
using System.IO.Abstractions;
using System.Text.Json;
using ManagedCommon;
using Microsoft.PowerToys.Settings.UI.Library.Interfaces;

namespace Microsoft.PowerToys.Settings.UI.Library
{
    /// <summary>
    /// Reads and writes Peek settings under %LOCALAPPDATA%\Microsoft\PowerToys.
    /// </summary>
    public class SettingsUtils
    {
        public const string DefaultFileName = "settings.json";
        private const string DefaultModuleName = "";

        private readonly IFile _file;
        private readonly SettingPath _settingsPath;
        private readonly JsonSerializerOptions _serializerOptions;

        public static SettingsUtils Default { get; } = new SettingsUtils();

        private SettingsUtils()
            : this(new FileSystem())
        {
        }

        public SettingsUtils(IFileSystem? fileSystem, JsonSerializerOptions? serializerOptions = null)
            : this(fileSystem?.File!, new SettingPath(fileSystem?.Directory, fileSystem?.Path), serializerOptions)
        {
        }

        public SettingsUtils(IFile file, SettingPath settingPath, JsonSerializerOptions? serializerOptions = null)
        {
            _file = file ?? throw new ArgumentNullException(nameof(file));
            _settingsPath = settingPath ?? throw new ArgumentNullException(nameof(settingPath));
            _serializerOptions = serializerOptions ?? new JsonSerializerOptions
            {
                MaxDepth = 0,
                IncludeFields = true,
                TypeInfoResolver = SettingsSerializationContext.Default,
            };
        }

        public bool SettingsExists(string powertoy = DefaultModuleName, string fileName = DefaultFileName)
        {
            return _file.Exists(_settingsPath.GetSettingsPath(powertoy, fileName));
        }

        public void CreateSettingsFolder(string powertoy = DefaultModuleName)
        {
            _settingsPath.CreateSettingsFolder(powertoy);
        }

        public void DeleteSettings(string powertoy = DefaultModuleName)
        {
            _settingsPath.DeleteSettings(powertoy);
        }

        public virtual T GetSettings<T>(string powertoy = DefaultModuleName, string fileName = DefaultFileName)
            where T : ISettingsConfig, new()
        {
            if (!SettingsExists(powertoy, fileName))
            {
                throw new FileNotFoundException();
            }

            var jsonSettingsString = _file.ReadAllText(_settingsPath.GetSettingsPath(powertoy, fileName)).Trim('\0');
            var typeInfo = _serializerOptions.TypeInfoResolver?.GetTypeInfo(typeof(T), _serializerOptions)
                ?? throw new InvalidOperationException($"Type {typeof(T).FullName} is not registered in SettingsSerializationContext.");

            var deserializedSettings = (T)JsonSerializer.Deserialize(jsonSettingsString, typeInfo)!;

            if (deserializedSettings.UpgradeSettingsConfiguration())
            {
                SaveSettings(deserializedSettings.ToJsonString(), powertoy, fileName);
            }

            return deserializedSettings;
        }

        public virtual T GetSettingsOrDefault<T>(string powertoy = DefaultModuleName, string fileName = DefaultFileName)
            where T : ISettingsConfig, new()
        {
            try
            {
                return GetSettings<T>(powertoy, fileName);
            }
            catch (JsonException ex)
            {
                Logger.LogError($"Exception encountered while loading {powertoy} settings.", ex);
            }
            catch (FileNotFoundException)
            {
                Logger.LogInfo($"Settings file {fileName} for {powertoy} was not found.");
            }

            var newSettingsItem = new T();
            SaveSettings(newSettingsItem.ToJsonString(), powertoy, fileName);
            return newSettingsItem;
        }

        public virtual void SaveSettings(string jsonSettings, string powertoy = DefaultModuleName, string fileName = DefaultFileName)
        {
            if (jsonSettings is null)
            {
                return;
            }

            try
            {
                if (!_settingsPath.SettingsFolderExists(powertoy))
                {
                    _settingsPath.CreateSettingsFolder(powertoy);
                }

                _file.WriteAllText(_settingsPath.GetSettingsPath(powertoy, fileName), jsonSettings);
            }
            catch (Exception e)
            {
                Logger.LogError($"Exception encountered while saving {powertoy} settings.", e);
#if DEBUG
                throw;
#endif
            }
        }

        public string GetSettingsFilePath(string powertoy = DefaultModuleName, string fileName = DefaultFileName)
        {
            return _settingsPath.GetSettingsPath(powertoy, fileName);
        }
    }
}
