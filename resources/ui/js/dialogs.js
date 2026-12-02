        window.showUpdateDialog = function(updateInfo) {
            const overlay = document.getElementById('update-dialog-overlay');
            const announcement = document.getElementById('update-dialog-announcement');
            const content = document.getElementById('update-dialog-content');
            const confirmBtn = document.getElementById('update-dialog-confirm');
            const cancelBtn = document.getElementById('update-dialog-cancel');

            if (!overlay || !announcement || !content || !confirmBtn || !cancelBtn) {
                console.error('Update dialog elements not found');
                return;
            }

            // 隐藏IE浏览框
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({ type: 'update-dialog-show' });
            }

            // 设置更新内容
            announcement.textContent = updateInfo.announcement || '';
            content.textContent = updateInfo.updateContent || '';

            // 绑定确定按钮事件 - 使用系统默认浏览器打开
            confirmBtn.onclick = function() {
                if (window.chrome && window.chrome.webview) {
                    window.chrome.webview.postMessage({
                        type: 'open-url',
                        url: updateInfo.downloadUrl
                    });
                }
                hideUpdateDialog();
            };

            // 绑定取消按钮事件
            cancelBtn.onclick = hideUpdateDialog;

            // 显示对话框
            overlay.classList.add('show');
        };

        /**
         * 隐藏更新对话框
         */
        function hideUpdateDialog() {
            const overlay = document.getElementById('update-dialog-overlay');
            if (overlay) {
                overlay.classList.remove('show');
            }
            // 恢复IE浏览框显示
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({ type: 'update-dialog-hide' });
            }
        }

        /**
         * 显示 Key 登录对话框
         */
        function showKeyLoginDialog() {
            const overlay = document.getElementById('key-login-overlay');
            const input = document.getElementById('key-login-input');
            const confirmBtn = document.getElementById('key-login-confirm');
            const cancelBtn = document.getElementById('key-login-cancel');

            if (!overlay || !input || !confirmBtn || !cancelBtn) {
                console.error('Key login dialog elements not found');
                return;
            }

            // 隐藏IE浏览框
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({ type: 'key-login-dialog-show' });
            }

            // 清空输入框
            input.value = '';

            // 绑定确定按钮事件
            confirmBtn.onclick = function() {
                const key = input.value.trim();
                if (key) {
                    if (window.chrome && window.chrome.webview) {
                        window.chrome.webview.postMessage({
                            type: 'key-login',
                            key: key
                        });
                    }
                }
                hideKeyLoginDialog();
            };

            // 绑定取消按钮事件
            cancelBtn.onclick = hideKeyLoginDialog;

            // 显示对话框
            overlay.classList.add('show');

            // 聚焦输入框
            setTimeout(function() {
                input.focus();
            }, 100);
        }

        /**
         * 隐藏 Key 登录对话框
         */
        function hideKeyLoginDialog() {
            const overlay = document.getElementById('key-login-overlay');
            if (overlay) {
                overlay.classList.remove('show');
            }
            // 恢复IE浏览框显示
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({ type: 'key-login-dialog-hide' });
            }
        }
