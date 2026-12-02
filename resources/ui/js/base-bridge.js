
        // 版本与窗口标题只取原生常量，避免 HTML 与宿主发布版本漂移。
        window.updateAppMetadata = function(metadata) {
            if (!metadata || typeof metadata.title !== 'string') return;
            document.title = metadata.title;
            var title = document.querySelector('.title-bar-title');
            if (title) title.textContent = metadata.title;
            if (typeof metadata.version === 'string') {
                document.documentElement.dataset.appVersion = metadata.version;
            }
        };

        // 全局函数定义 - 必须在 DOM 元素之前定义
        function openTab(evt, tabName) {
            var tabContents = document.getElementsByClassName('tab-content');
            for (var i = 0; i < tabContents.length; i++) {
                tabContents[i].className = tabContents[i].className.replace(' active', '');
            }
            var tabButtons = document.getElementsByClassName('tab-button');
            for (var i = 0; i < tabButtons.length; i++) {
                tabButtons[i].className = tabButtons[i].className.replace(' active', '');
            }
            var activeTab = document.getElementById(tabName);
            activeTab.className += ' active';
            evt.currentTarget.className += ' active';

            if (typeof reanimateTabContent === 'function') {
                reanimateTabContent(activeTab);
            }
        }

        function openSubTab(evt, tabName) {
            var tabContents = document.getElementsByClassName('sub-tab-content');
            for (var i = 0; i < tabContents.length; i++) {
                tabContents[i].className = tabContents[i].className.replace(' active', '');
            }
            var tabButtons = document.getElementsByClassName('sub-tab-button');
            for (var i = 0; i < tabButtons.length; i++) {
                tabButtons[i].className = tabButtons[i].className.replace(' active', '');
            }
            document.getElementById(tabName).className += ' active';
            evt.currentTarget.className += ' active';
            if (tabName === 'sub-taskzone') {
                if (typeof window.updateTaskZoneStatus === 'function') {
                    window.updateTaskZoneStatus(
                        window.isTaskZoneRunning ? '正在执行任务区...' : '等待开始',
                        window.isTaskZoneRunning
                    );
                }
                var huangchengWeijiPanel = document.getElementById('huangcheng-weiji-panel');
                if (huangchengWeijiPanel && !huangchengWeijiPanel.hidden && typeof window.refreshHuangchengWeijiTaskProgress === 'function') {
                    window.refreshHuangchengWeijiTaskProgress();
                }
                if (huangchengWeijiPanel && !huangchengWeijiPanel.hidden && typeof window.renderHuangchengWeijiTasks === 'function') {
                    window.renderHuangchengWeijiTasks();
                }
            }
            if (tabName === 'sub-spiritcollect') {
                refreshSpiritPanel();
            }
        }

        // 调试信息接收函数
        window.addBattleData = function(type, data) {
            if (type === 'debug_alert') {
                if (typeof updateHelperInfo === 'function') {
                    updateHelperInfo(data);
                }
                return;
            }
            // 其余类型统一进辅助提示，不要再让后面的同名定义覆盖掉 debug_alert。
            var helperText = document.getElementById('helper-text');
            if (helperText) {
                helperText.textContent = '[' + type + '] ' + data;
                helperText.classList.remove('slide-in');
                void helperText.offsetWidth;
                helperText.classList.add('slide-in');
            }
        };

        // 辅助提示功能
        function updateHelperInfo(text) {
            const helperText = document.getElementById('helper-text');
            if (helperText) {
                // 添加滑动特效
                helperText.classList.remove('slide-in');
                // 触发重排
                void helperText.offsetWidth;
                // 更新文本
                helperText.textContent = text;
                // 添加滑动特效类
                helperText.classList.add('slide-in');
            }
        }

        function resetAnimation(element) {
            // 重置动画效果
            element.style.animation = 'none';
            element.offsetHeight; // 强制重排
            element.style.animation = '';
        }

        function reanimateTabContent(tabContent) {
            // 重新触发当前标签页内所有元素的动画
            var elements = tabContent.querySelectorAll('.section-title, .control-group, .input, .btn, .list-view, .list-item, .form-row, .divider, .panel-animate');

            // 设置递增的延迟时间
            var delay = 0.02;
            for (var i = 0; i < elements.length; i++) {
                var element = elements[i];
                resetAnimation(element);

                // 根据元素类型设置不同的动画延迟
                if (element.classList.contains('section-title')) {
                    element.style.animationDelay = delay + 's';
                    delay += 0.02;
                } else if (element.classList.contains('control-group') || element.classList.contains('form-row')) {
                    element.style.animationDelay = delay + 's';
                    delay += 0.02;
                } else if (element.classList.contains('input') || element.classList.contains('btn')) {
                    element.style.animationDelay = delay + 's';
                    delay += 0.01;
                } else if (element.classList.contains('list-view')) {
                    element.style.animationDelay = delay + 's';
                    delay += 0.02;
                } else if (element.classList.contains('list-item')) {
                    element.style.animationDelay = delay + 's';
                    delay += 0.01;
                } else if (element.classList.contains('divider')) {
                    element.style.animationDelay = delay + 's';
                    delay += 0.01;
                } else if (element.classList.contains('panel-animate')) {
                    element.style.animationDelay = delay + 's';
                    delay += 0.015;
                }
            }
        }

        // 绑定基础功能按钮事件
        var refreshGameBtn = document.getElementById('refresh-game');
        var refreshNoLoginBtn = document.getElementById('refresh-no-login');
        var muteGameBtn = document.getElementById('mute-game');
        var clearIECacheBtn = document.getElementById('clear-ie-cache');
        var copyKeyBtn = document.getElementById('copy-key');
        var keyLoginBtn = document.getElementById('key-login');
        var clearIECacheResetTimer = null;

        // 刷新游戏按钮
        if (refreshGameBtn) {
            refreshGameBtn.addEventListener('click', function() {
                if (window.chrome && window.chrome.webview) {
                    window.chrome.webview.postMessage('refresh-game');
                }
            });
        }

        // 复制 Key 按钮
        if (copyKeyBtn) {
            copyKeyBtn.addEventListener('click', function() {
                if (window.chrome && window.chrome.webview) {
                    window.chrome.webview.postMessage({ type: 'copy-login-key' });
                }
            });
        }

        // Key 登录按钮
        if (keyLoginBtn) {
            keyLoginBtn.addEventListener('click', function() {
                showKeyLoginDialog();
            });
        }

        // 不换号刷新按钮
        if (refreshNoLoginBtn) {
            refreshNoLoginBtn.addEventListener('click', function() {
                if (window.chrome && window.chrome.webview) {
                    window.chrome.webview.postMessage('refresh-no-login');
                }
            });
        }

        // 游戏静音按钮
        if (muteGameBtn) {
            muteGameBtn.addEventListener('click', function() {
                if (window.chrome && window.chrome.webview) {
                    window.chrome.webview.postMessage('mute-game');
                }
            });
        }

        // 清理 IE 缓存按钮
        if (clearIECacheBtn) {
            clearIECacheBtn.addEventListener('click', function() {
                var clearCacheText = document.getElementById('clear-cache-text');

                if (!clearCacheText || !window.chrome || !window.chrome.webview) {
                    return;
                }

                if (clearIECacheResetTimer) {
                    clearTimeout(clearIECacheResetTimer);
                    clearIECacheResetTimer = null;
                }

                clearIECacheBtn.disabled = true;
                clearIECacheBtn.classList.remove('cache-cleared', 'cache-clear-failed');
                clearIECacheBtn.classList.add('cache-clearing');
                clearCacheText.textContent = '清理中';
                window.chrome.webview.postMessage('clear-ie-cache');
            });
        }

        // 更新静音按钮状态的函数
        window.updateMuteButtonState = function(isMuted) {
            var muteGameBtn = document.getElementById('mute-game');
            var muteText = document.getElementById('mute-text');

            if (muteGameBtn && muteText) {
                if (isMuted) {
                    muteGameBtn.classList.add('muted');
                    muteText.textContent = '恢复声音';
                } else {
                    muteGameBtn.classList.remove('muted');
                    muteText.textContent = '游戏静音';
                }
            }
        };

        window.onClearIECacheFinished = function(success) {
            var clearIECacheBtn = document.getElementById('clear-ie-cache');
            var clearCacheText = document.getElementById('clear-cache-text');

            if (!clearIECacheBtn || !clearCacheText) {
                return;
            }

            clearIECacheBtn.disabled = false;
            clearIECacheBtn.classList.remove('cache-clearing');
            clearIECacheBtn.classList.toggle('cache-cleared', !!success);
            clearIECacheBtn.classList.toggle('cache-clear-failed', !success);
            clearCacheText.textContent = success ? '已清理' : '清理失败';

            if (clearIECacheResetTimer) {
                clearTimeout(clearIECacheResetTimer);
            }

            clearIECacheResetTimer = setTimeout(function() {
                clearIECacheBtn.classList.remove('cache-cleared', 'cache-clear-failed');
                clearCacheText.textContent = '清理缓存';
            }, 1800);
        };
