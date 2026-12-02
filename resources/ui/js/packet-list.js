        // ==================== 封包列表渲染 ====================
        // 封包是高频事件：一次批量刷新可能有几十上百条。旧实现逐条
        // createElement + innerHTML + scrollTop，等于每包一次 HTML 解析
        // 和一次强制同步布局（读 scrollHeight 会让浏览器立刻重排），
        // 累积成 O(n^2)。这里改成「拼一次字符串 + 一次插入 + 一帧滚动」。

        // 渲染行数上限，与 C++ 侧 kPacketUiRenderLimit 保持一致。
        window.packetRenderLimit = 800;

        window.__escapePacketHtml = function(value) {
            return String(value === undefined || value === null ? '' : value).replace(/[&<>"']/g, function(ch) {
                if (ch === '&') return '&amp;';
                if (ch === '<') return '&lt;';
                if (ch === '>') return '&gt;';
                if (ch === '"') return '&quot;';
                return '&#39;';
            });
        };

        // 一条记录 = [序号(1基), 是否发送(1/0), hex, 时间, 标签]
        window.__buildPacketRowHtml = function(item) {
            var index = item[0];
            var isSend = item[1] === 1;
            var displayDirection = isSend ? '发送' : '接收';
            var hex = window.__escapePacketHtml(item[2]);
            var time = window.__escapePacketHtml(item[3]);
            var label = window.__escapePacketHtml(item[4] || '-');
            var dirColor = isSend ? '#0078d4' : '#2e7d32';
            var dirBg = isSend ? 'rgba(0, 120, 212, 0.08)' : 'rgba(46, 125, 50, 0.08)';

            // 整行只做一次字符串拼接，由调用方一次插入；不再逐行 innerHTML。
            return '<div class="packet-item" data-index="' + (index - 1) + '">'
                + '<div style="padding: 6px 8px; border-bottom: 1px solid var(--color-border-hover); cursor: pointer;">'
                +   '<div style="display: flex; align-items: center; gap: 8px; margin-bottom: 4px;">'
                +     '<div style="width: 25px; flex-shrink: 0; font-weight: 600; color: var(--color-text-secondary); font-size: 9px; text-align: center;">' + index + '.</div>'
                +     '<div style="width: 30px; flex-shrink: 0; font-weight: 600; color: ' + dirColor + '; font-size: 9px; background: ' + dirBg + '; padding: 2px 4px; border-radius: 2px; text-align: center;">' + displayDirection + '</div>'
                +     '<div style="width: 50px; flex-shrink: 0; color: var(--color-text-secondary); font-size: 8px; font-family: \'Consolas\', monospace;">' + time + '</div>'
                +     '<div style="flex: 1; min-width: 0; color: var(--color-primary); font-size: 8px; font-weight: 500; white-space: nowrap; overflow: hidden; text-overflow: ellipsis;">' + label + '</div>'
                +   '</div>'
                +   '<div class="packet-hex" style="color: var(--color-text-primary); font-family: \'Consolas\', monospace; font-size: 8px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; padding-left: 4px;">' + hex + '</div>'
                + '</div>'
                + '</div>';
        };

        // 列表世代号：整表重建时递增。已经投递出去、但晚于重建执行的
        // 增量批次带的是旧世代号，直接丢弃，否则新表尾部会被旧行串色。
        window.__packetGeneration = 0;

        // 合并到下一帧再滚：每次插入都读 scrollHeight 会强制同步布局。
        window.__packetScrollPending = false;
        window.__packetScrollNearBottom = true;
        window.schedulePacketListScroll = function(nearBottom) {
            if (typeof nearBottom === 'boolean') {
                window.__packetScrollNearBottom = nearBottom;
            }
            if (window.__packetScrollPending) return;
            window.__packetScrollPending = true;

            var run = function() {
                window.__packetScrollPending = false;
                var el = document.getElementById('packet-list-items');
                if (el && window.__packetScrollNearBottom) {
                    el.scrollTop = el.scrollHeight;
                }
            };
            if (window.requestAnimationFrame) {
                window.requestAnimationFrame(run);
            } else {
                window.setTimeout(run, 16);
            }
        };

        // C++ 端批量刷新入口：items 是所有新增行，total 是内存列表里的真实条数。
        window.addPacketsToList = function(items, total, generation) {
            var pListItems = document.getElementById('packet-list-items');
            if (!pListItems || !items || !items.length) return;
            if (typeof generation === 'number' && generation !== window.__packetGeneration) {
                return;  // 属于上一世代的批次，整表已经重建过了
            }

            // 先判断用户是否停在底部：插入之后 scrollHeight 已经变了，再判断就晚了。
            var nearBottom = (pListItems.scrollHeight - pListItems.scrollTop - pListItems.clientHeight) < 48;

            var html = '';
            for (var i = 0; i < items.length; i++) {
                html += window.__buildPacketRowHtml(items[i]);
            }
            pListItems.insertAdjacentHTML('beforeend', html);

            // 行数封顶：只留最近若干行，更早的仍留在 C++ 内存列表里可删。
            var overflow = pListItems.children.length - window.packetRenderLimit;
            for (var j = 0; j < overflow; j++) {
                if (!pListItems.firstElementChild) break;
                pListItems.removeChild(pListItems.firstElementChild);
            }

            if (typeof total === 'number') {
                window.updatePacketCount(total);
            }
            window.schedulePacketListScroll(nearBottom);
        };

        // 整表重建入口：一次 innerHTML 替换，替代原先的「清空 + n 次 ExecuteScript」。
        let packetDeletePending = false;
        function setPacketDeletePending(pending) {
            packetDeletePending = pending;
            document.getElementById('delete-selected-packets').disabled = pending;
        }
        window.replacePacketList = function(items, total, generation) {
            var pListItems = document.getElementById('packet-list-items');
            if (!pListItems) return;
            if (typeof generation === 'number') {
                if (generation < window.__packetGeneration) return;
                if (generation > window.__packetGeneration) setPacketDeletePending(false);
                window.__packetGeneration = generation;
            }

            var html = '';
            if (items && items.length) {
                for (var i = 0; i < items.length; i++) {
                    html += window.__buildPacketRowHtml(items[i]);
                }
            }
            pListItems.innerHTML = html;

            if (typeof total === 'number') {
                window.updatePacketCount(total);
            }
            window.schedulePacketListScroll(true);
        };

        // 单条入口保留，供旧的调用点与调试时使用。
        window.addPacketToList = function(index, direction, hex, time, label) {
            var isSend = (direction === '发送包' || direction === '发送') ? 1 : 0;
            window.addPacketsToList([[index, isSend, hex, time, label]]);
        };
        window.addPacketToUI = window.addPacketToList; // 兼容性别名
