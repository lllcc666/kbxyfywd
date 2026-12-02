        // 辅助日志管理
        let helperLogSequence = 0;
        window.helperLogData = [];
        // 日志最多保留 1000 条，超出后一次丢弃最早的 200 条（减少裁剪频率）。
        window.helperLogLimit = 1000;
        window.helperLogTrimStep = 200;

        // 自动滚到底部：合并到下一帧，避免每条日志都触发一次强制同步布局
        // （日志列表是滚动容器，逐条读 scrollHeight 会累积成 O(n^2)）
        window.scheduleHelperLogScroll = function() {
            if (window.__helperLogScrollPending) return;
            window.__helperLogScrollPending = true;
            var run = function() {
                window.__helperLogScrollPending = false;
                var logList = document.getElementById('helper-log-list');
                if (logList) {
                    logList.scrollTop = logList.scrollHeight;
                }
            };
            if (window.requestAnimationFrame) {
                window.requestAnimationFrame(run);
            } else {
                window.setTimeout(run, 0);
            }
        };

        // 更新日志计数（样式依赖 <b> 高亮数字）
        window.updateHelperLogCount = function() {
            var logCount = document.getElementById('helper-log-count');
            if (logCount) {
                logCount.innerHTML = '共 <b>' + window.helperLogData.length + '</b> 条';
            }
        };

        // 渲染空状态占位（表头是滚动容器的固定首个子元素，这里只增删行与占位）
        window.renderHelperLogEmpty = function() {
            var logList = document.getElementById('helper-log-list');
            if (!logList) return;
            // 移除所有数据行与已有占位，保留表头
            var olds = logList.querySelectorAll('.log-row, .log-empty');
            for (var i = 0; i < olds.length; i++) {
                logList.removeChild(olds[i]);
            }
            var empty = document.createElement('div');
            empty.className = 'log-empty';
            empty.innerHTML =
                '<svg viewBox="0 0 16 16" xmlns="http://www.w3.org/2000/svg">' +
                    '<path d="M4.4 2.4h4.9l2.9 2.9v8.3a.9.9 0 0 1-.9.9H4.4a.9.9 0 0 1-.9-.9V3.3a.9.9 0 0 1 .9-.9z"/>' +
                    '<path d="M9.3 2.4v2.9h2.9"/>' +
                    '<path d="M5.9 8.7h4.2"/>' +
                    '<path d="M5.9 11.2h4.2"/>' +
                '</svg>' +
                '<span>暂无日志记录</span>';
            logList.appendChild(empty);
        };

        // 添加辅助日志
        window.addHelperLog = function(text) {
            var logList = document.getElementById('helper-log-list');
            if (!logList) return;

            // 如果是第一条日志，移除"暂无日志记录"提示（不动表头）
            if (window.helperLogData.length === 0) {
                var olds = logList.querySelectorAll('.log-row, .log-empty');
                for (var i = 0; i < olds.length; i++) {
                    logList.removeChild(olds[i]);
                }
            }

            // 创建时间戳
            var now = new Date();
            var timeStr = now.getHours().toString().padStart(2, '0') + ':' +
                         now.getMinutes().toString().padStart(2, '0') + ':' +
                         now.getSeconds().toString().padStart(2, '0');

            // 添加到数据数组
            var logItem = {
                index: ++helperLogSequence,
                time: timeStr,
                content: text
            };
            window.helperLogData.push(logItem);

            // 长时间挂机时日志只增不减，DOM 行和数组都会无限增长。
            // 超过上限后按块丢弃最早的行（数据与 DOM 一起丢），保持两边的对应关系。
            if (window.helperLogData.length > window.helperLogLimit) {
                window.helperLogData.splice(0, window.helperLogTrimStep);
                for (var trim = 0; trim < window.helperLogTrimStep; trim++) {
                    var oldest = logList.querySelector('.log-row');
                    if (!oldest) break;
                    logList.removeChild(oldest);
                }
            }

            // 添加到UI：用 textContent 填充内容，避免日志文本破坏表格布局
            var logDiv = document.createElement('div');
            logDiv.className = 'log-row';

            var cellIndex = document.createElement('div');
            cellIndex.className = 'log-cell log-cell-index';
            cellIndex.textContent = logItem.index;

            var cellTime = document.createElement('div');
            cellTime.className = 'log-cell log-cell-time';
            cellTime.textContent = logItem.time;

            var cellText = document.createElement('div');
            cellText.className = 'log-cell log-cell-text';
            cellText.textContent = logItem.content;
            cellText.title = logItem.content;

            logDiv.appendChild(cellIndex);
            logDiv.appendChild(cellTime);
            logDiv.appendChild(cellText);

            logList.appendChild(logDiv);
            window.scheduleHelperLogScroll();

            // 更新统计信息
            window.updateHelperLogCount();
        };

        // 清空辅助日志
        window.clearHelperLog = function() {
            helperLogSequence = 0;
            window.helperLogData = [];
            window.renderHelperLogEmpty();
            window.updateHelperLogCount();
        };

        // 更新辅助提示文本
        window.updateHelperText = function(text) {
            var el = document.getElementById('helper-text');
            if (el) {
                el.textContent = text;
                el.classList.remove('slide-in');
                void el.offsetWidth; // 触发重绘
                el.classList.add('slide-in');
            }

            // 同时添加到辅助日志
            window.addHelperLog(text);
            if (text === '跳层完成' && dungeonJumpState === 'requested') {
                // 完成日志先于原生恢复现场；仍应等停止回执再允许下一次启动。
                updateDungeonStatus('跳层完成。请点停止，等待恢复后可再次跳层。', 'success');
            } else if (text === '精魄系统：验证玩家信息失败' && spiritVerification) {
                spiritVerification = null;
                updateSpiritGiftButton();
                updateSpiritStatus(text, 'error');
            } else if (text === '精魄系统：发送精魄失败' && spiritSending) {
                spiritSending = false;
                updateSpiritGiftButton();
                updateSpiritStatus(text, 'error');
            }
        };

        // 日常活动完成回调
        window.onDailyTaskComplete = function(completedCount, totalCount) {
            window.updateDailyTaskStatus('已完成 ' + completedCount + '/' + totalCount + ' 项日常活动', false);
            window.updateHelperText('已完成 ' + completedCount + '/' + totalCount + ' 项日常活动');
        };
